#include "mikupan/mikupan_region.h"
#include "mikupan_gpu.h"

#include "mikupan/debug/mikupan_logging_c.h"
#include "mikupan/mikupan_utils.h"
#include "mikupan_pipeline.h"
#include "mikupan_shader.h"
#include "mikupan_profiler.h"
#include "mikupan_gl_compat.h"
#include "SDL3/SDL_properties.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define MIKUPAN_GPU_MAX_BUFFERS 8192
#define MIKUPAN_GPU_MAX_TEXTURES 8192
#define MIKUPAN_GPU_MAX_VAOS 4096
#define MIKUPAN_GPU_MAX_PIPELINES 4096

#define MIKUPAN_DEPTH_QUERY_REFERENCE_WIDTH PS2_RESOLUTION_X_INT
#define MIKUPAN_DEPTH_QUERY_REFERENCE_HEIGHT (PS2_RESOLUTION_Y_INT / 2)
#define MIKUPAN_DEPTH_QUERY_SCREEN_MARGIN 32.0f
#define MIKUPAN_DEPTH_QUERY_SCREEN_RADIUS 16
#define MIKUPAN_DEPTH_QUERY_MIN_READ_RADIUS 4
#define MIKUPAN_DEPTH_QUERY_MAX_READ_RADIUS 32


MIKUPAN_NAMESPACE_BEGIN

typedef struct
{
    SDL_GPUBuffer* buffer;
    unsigned int size;
    MikuPan_GPUBufferKind kind;
    void* cpu_data;
    /* Streamed buffers own no GPU buffer. Each upload points them at a range of
     * a shared arena chunk (below) that stays valid until the frame ends. */
    int streamed;
    SDL_GPUBuffer* stream_buffer;
    unsigned int stream_offset;
    Uint64 stream_frame;
    /* The last upload failed, so the contents must not be drawn. */
    int upload_failed;
} GPUBufferEntry;

typedef struct
{
    SDL_GPUTexture* texture;
    SDL_GPUSampler* sampler;
    SDL_GPUSampler* sampler_nearest;
    int width;
    int height;
    SDL_GPUTextureFormat format;
    SDL_GPUTextureUsageFlags usage;
} GPUTextureEntry;

typedef struct
{
    int pipeline_type;
    unsigned int num_buffers;
    unsigned int buffers[4];
    unsigned int ibo;
} GPUVaoEntry;

typedef struct
{
    int used;
    int shader_index;
    /* The pipeline's vertex layout depends only on the vertex-format type, not
     * on which VAO instance is bound — so the cache keys on pipeline_type. Keying
     * on the VAO id (as it did before) created a duplicate pipeline for every
     * mesh-cache entry and leaked them when entries were destroyed (e.g. each
     * time an enemy model spawned/despawned). */
    int pipeline_type;
    unsigned int primitive;
    unsigned int state_hash;
    SDL_GPUTextureFormat color_format;
    SDL_GPUTextureFormat depth_format;
    int sample_count;
    SDL_GPUGraphicsPipeline* pipeline;
} GPUPipelineEntry;

typedef struct
{
    int depth_test;
    int depth_write;
    SDL_GPUCompareOp compare;
    int blend;
    MikuPan_GPUBlendMode blend_mode;
    float blend_constant;
    SDL_GPUCullMode cull_mode;
    SDL_GPUFillMode fill_mode;
    SDL_GPUColorComponentFlags color_mask;
    int color_mask_enabled;
    int depth_bias;
} GPURenderState;

MikuPan_GPUBlendMode MikuPan_GPUBlendModeFromGSAlpha(u_long gs_alpha)
{
    if ((gs_alpha & 0xff) == 0x64 && ((gs_alpha >> 32) & 0xff) <= 128)
    {
        return (MikuPan_GPUBlendMode)(MIKUPAN_GPU_BLEND_FIXED_ALPHA |
                                      (((gs_alpha >> 32) & 0xff) << 8));
    }
    switch (gs_alpha & 0xff)
    {
        case MIKUPAN_GS_ALPHA_ADDITIVE:
        case MIKUPAN_GS_ALPHA_DST_BOOST:
            return MIKUPAN_GPU_BLEND_ADDITIVE;

        case MIKUPAN_GS_ALPHA_SUBTRACTIVE:
            return MIKUPAN_GPU_BLEND_SUBTRACTIVE;

        case MIKUPAN_GS_ALPHA_DST_MINUS_SRC:
            return MIKUPAN_GPU_BLEND_SRC_TIMES_DST_ADD;

        case MIKUPAN_GS_ALPHA_SRC_MINUS_DST_ALPHA:
            /* (Cs - Cd) * As + 0, used by the PS2 contrast pass. */
            return MIKUPAN_GPU_BLEND_SRC_MINUS_DST_ALPHA;

        case MIKUPAN_GS_ALPHA_NORMAL:
        default:
            return MIKUPAN_GPU_BLEND_NORMAL;
    }
}

static SDL_GPUDevice* g_device = NULL;
static SDL_Window* g_window = NULL;
static SDL_GPUCommandBuffer* g_cmd = NULL;
static SDL_GPURenderPass* g_pass = NULL;
static SDL_GPUTexture* g_swapchain = NULL;
static SDL_GPUTextureFormat g_swapchain_format = SDL_GPU_TEXTUREFORMAT_INVALID;
static int g_swapchain_vsync = 1;

/* A swapchain texture cannot be read back, so a captured frame is drawn into
 * this texture first and copied to the window afterwards. */
static MikuPan_GPUWindowCaptureCallback g_window_capture_done = NULL;
static SDL_GPUTexture* g_window_capture = NULL;
static int g_window_capture_width = 0;
static int g_window_capture_height = 0;
static int g_swapchain_hdr_requested = 0;
static int g_swapchain_hdr_active = 0;

static SDL_GPUTexture* g_fallback_texture = NULL;
static SDL_GPUSampler* g_fallback_sampler = NULL;

#define MIKUPAN_XFER_FRAMES_IN_FLIGHT 3
#define MIKUPAN_XFER_POOL_MAX 1024
#define MIKUPAN_XFER_TRIM_FRAMES                                               \
    600 /* ~10s at 60fps before an idle buffer is freed */

typedef struct
{
    SDL_GPUTransferBuffer* buffer;
    unsigned int size;
    Uint64 last_frame;
} GPUTransferPoolEntry;

static GPUTransferPoolEntry g_xfer_pool[MIKUPAN_XFER_POOL_MAX];
static int g_xfer_pool_count = 0;
static Uint64 g_gpu_frame = 0;

/// Acquire a pooled transfer buffer of at least `size`. The pool owns it — the
/// caller maps (cycle=true) and records the copy, but must NOT release it.
static SDL_GPUTransferBuffer* AcquireUploadTransfer(unsigned int size)
{
    int best = -1;

    for (int i = 0; i < g_xfer_pool_count; i++)
    {
        GPUTransferPoolEntry* e = &g_xfer_pool[i];
        if (e->buffer == NULL || e->size < size)
        {
            continue;
        }

        if ((g_gpu_frame - e->last_frame) >= MIKUPAN_XFER_FRAMES_IN_FLIGHT
            && (best < 0 || e->size < g_xfer_pool[best].size))
        {
            best = i;
        }
    }
    if (best >= 0)
    {
        g_xfer_pool[best].last_frame = g_gpu_frame;
        return g_xfer_pool[best].buffer;
    }

    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = size;
    SDL_GPUTransferBuffer* buf = SDL_CreateGPUTransferBuffer(g_device, &info);

    if (buf == NULL)
    {
        return NULL;
    }

    int slot = g_xfer_pool_count;

    if (slot >= MIKUPAN_XFER_POOL_MAX)
    {
        /* Pool full (pathological). Evict the least-recently-used entry; the
         * release is deferred by SDL until the GPU is done, so it's safe. */
        slot = 0;
        for (int i = 1; i < g_xfer_pool_count; i++)
        {
            if (g_xfer_pool[i].last_frame < g_xfer_pool[slot].last_frame)
            {
                slot = i;
            }
        }
        SDL_ReleaseGPUTransferBuffer(g_device, g_xfer_pool[slot].buffer);
    }
    else
    {
        g_xfer_pool_count++;
    }

    g_xfer_pool[slot].buffer = buf;
    g_xfer_pool[slot].size = size;
    g_xfer_pool[slot].last_frame = g_gpu_frame;

    return buf;
}

/// Free pool buffers idle for a long time so a one-off heavy area doesn't pin
/// transfer memory forever. Called once per frame.
static void TrimUploadTransferPool(void)
{
    for (int i = 0; i < g_xfer_pool_count; i++)
    {
        GPUTransferPoolEntry* e = &g_xfer_pool[i];

        if (e->buffer != NULL
            && (g_gpu_frame - e->last_frame) >= MIKUPAN_XFER_TRIM_FRAMES)
        {
            SDL_ReleaseGPUTransferBuffer(g_device, e->buffer);
            *e = g_xfer_pool[g_xfer_pool_count - 1];
            g_xfer_pool_count--;
            i--;
        }
    }
}

/// Per-frame arena for geometry that is rebuilt on every draw.
///
/// Uploading into one shared buffer with cycle=true makes SDL keep a full-size
/// copy of that buffer for every upload still in flight, and a copy pass cannot
/// run inside a render pass, so each quad also cost a store and reload of the
/// scene targets. Instead, every upload gets its own range of a chunk, and the
/// chunks are filled by one command buffer submitted ahead of the draws.
#define MIKUPAN_STREAM_CHUNK_MAX 1024
#define MIKUPAN_STREAM_VERTEX_CHUNK_SIZE (1024u * 1024u)
#define MIKUPAN_STREAM_INDEX_CHUNK_SIZE (256u * 1024u)
/* Storage buffers are bound without an offset, so each upload gets a chunk to
 * itself, sized for a 256-bone palette. */
#define MIKUPAN_STREAM_STORAGE_CHUNK_SIZE (16u * 1024u)
#define MIKUPAN_STREAM_ALIGNMENT 16u

typedef struct
{
    SDL_GPUBuffer* buffer;
    SDL_GPUTransferBuffer* transfer;
    Uint8* mapped; /* non-NULL while draws recorded so far still need a flush */
    unsigned int capacity;
    unsigned int used;
    MikuPan_GPUBufferKind kind;
    Uint64 last_frame;
} GPUStreamChunk;

static GPUStreamChunk g_stream_chunks[MIKUPAN_STREAM_CHUNK_MAX];
static int g_stream_chunk_count = 0;

static void ReleaseStreamChunk(GPUStreamChunk* chunk)
{
    if (chunk->mapped != NULL)
    {
        SDL_UnmapGPUTransferBuffer(g_device, chunk->transfer);
    }
    if (chunk->transfer != NULL)
    {
        SDL_ReleaseGPUTransferBuffer(g_device, chunk->transfer);
    }
    if (chunk->buffer != NULL)
    {
        SDL_ReleaseGPUBuffer(g_device, chunk->buffer);
    }
    *chunk = GPUStreamChunk{};
}

static GPUStreamChunk* CreateStreamChunk(MikuPan_GPUBufferKind kind,
                                         unsigned int size)
{
    if (g_stream_chunk_count >= MIKUPAN_STREAM_CHUNK_MAX)
    {
        SDL_SetError("stream chunk limit reached");
        return NULL;
    }

    unsigned int chunk_size = MIKUPAN_STREAM_VERTEX_CHUNK_SIZE;
    SDL_GPUBufferUsageFlags usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    if (kind == MIKUPAN_GPU_BUFFER_INDEX)
    {
        chunk_size = MIKUPAN_STREAM_INDEX_CHUNK_SIZE;
        usage = SDL_GPU_BUFFERUSAGE_INDEX;
    }
    else if (kind == MIKUPAN_GPU_BUFFER_STORAGE)
    {
        chunk_size = MIKUPAN_STREAM_STORAGE_CHUNK_SIZE;
        usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    }

    GPUStreamChunk chunk = {};
    chunk.kind = kind;
    chunk.capacity = (size + chunk_size - 1) / chunk_size * chunk_size;

    SDL_GPUBufferCreateInfo buffer_info = {};
    buffer_info.usage = usage;
    buffer_info.size = chunk.capacity;
    chunk.buffer = SDL_CreateGPUBuffer(g_device, &buffer_info);

    SDL_GPUTransferBufferCreateInfo transfer_info = {};
    transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transfer_info.size = chunk.capacity;
    chunk.transfer = SDL_CreateGPUTransferBuffer(g_device, &transfer_info);

    if (chunk.buffer == NULL || chunk.transfer == NULL)
    {
        ReleaseStreamChunk(&chunk);
        return NULL;
    }

    g_stream_chunks[g_stream_chunk_count] = chunk;
    return &g_stream_chunks[g_stream_chunk_count++];
}

/// Copy `data` into this frame's arena. Returns 0, leaving the outputs alone,
/// when no memory could be had.
static int StreamData(MikuPan_GPUBufferKind kind, const void* data,
                      unsigned int size, SDL_GPUBuffer** out_buffer,
                      unsigned int* out_offset)
{
    GPUStreamChunk* chunk = NULL;

    for (int i = 0; kind != MIKUPAN_GPU_BUFFER_STORAGE
                    && i < g_stream_chunk_count && chunk == NULL; i++)
    {
        GPUStreamChunk* c = &g_stream_chunks[i];
        if (c->kind == kind && c->mapped != NULL && c->capacity - c->used >= size)
        {
            chunk = c;
        }
    }

    if (chunk == NULL)
    {
        /* Smallest chunk that fits and that the GPU has finished reading. */
        for (int i = 0; i < g_stream_chunk_count; i++)
        {
            GPUStreamChunk* c = &g_stream_chunks[i];
            if (c->kind == kind && c->mapped == NULL && c->capacity >= size
                && (g_gpu_frame - c->last_frame) >= MIKUPAN_XFER_FRAMES_IN_FLIGHT
                && (chunk == NULL || c->capacity < chunk->capacity))
            {
                chunk = c;
            }
        }

        if (chunk == NULL)
        {
            chunk = CreateStreamChunk(kind, size);
        }
        if (chunk == NULL)
        {
            return 0;
        }

        chunk->mapped = (Uint8*) SDL_MapGPUTransferBuffer(g_device,
                                                          chunk->transfer, true);
        chunk->used = 0;
        if (chunk->mapped == NULL)
        {
            return 0;
        }
    }

    memcpy(chunk->mapped + chunk->used, data, size);
    *out_buffer = chunk->buffer;
    *out_offset = chunk->used;
    chunk->last_frame = g_gpu_frame;
    chunk->used += (size + MIKUPAN_STREAM_ALIGNMENT - 1)
                   & ~(MIKUPAN_STREAM_ALIGNMENT - 1);
    if (chunk->used > chunk->capacity)
    {
        chunk->used = chunk->capacity;
    }
    return 1;
}

/// Submit the arena data written since the last flush. Must run before the
/// command buffer holding the draws that read it is submitted.
static void FlushStreamData(void)
{
    SDL_GPUCommandBuffer* cmd = NULL;
    SDL_GPUCopyPass* copy = NULL;

    for (int i = 0; i < g_stream_chunk_count; i++)
    {
        GPUStreamChunk* chunk = &g_stream_chunks[i];
        if (chunk->mapped == NULL)
        {
            continue;
        }

        SDL_UnmapGPUTransferBuffer(g_device, chunk->transfer);
        chunk->mapped = NULL;

        if (cmd == NULL)
        {
            cmd = SDL_AcquireGPUCommandBuffer(g_device);
            if (cmd == NULL)
            {
                info_log("Stream upload command buffer failed: %s",
                         SDL_GetError());
                continue;
            }
            copy = SDL_BeginGPUCopyPass(cmd);
        }

        SDL_GPUTransferBufferLocation src = {};
        src.transfer_buffer = chunk->transfer;
        SDL_GPUBufferRegion dst = {};
        dst.buffer = chunk->buffer;
        dst.size = chunk->used;
        /* Never cycle here: recorded draws are already bound to this buffer. */
        SDL_UploadToGPUBuffer(copy, &src, &dst, false);
    }

    if (cmd != NULL)
    {
        SDL_EndGPUCopyPass(copy);
        if (!SDL_SubmitGPUCommandBuffer(cmd))
        {
            info_log("Stream upload submit failed: %s", SDL_GetError());
        }
    }
}

/// Free chunks that only a past heavy scene needed.
static void TrimStreamChunks(void)
{
    for (int i = 0; i < g_stream_chunk_count; i++)
    {
        GPUStreamChunk* chunk = &g_stream_chunks[i];
        if (chunk->mapped == NULL
            && (g_gpu_frame - chunk->last_frame) >= MIKUPAN_XFER_TRIM_FRAMES)
        {
            ReleaseStreamChunk(chunk);
            g_stream_chunks[i] = g_stream_chunks[g_stream_chunk_count - 1];
            g_stream_chunks[--g_stream_chunk_count] = GPUStreamChunk{};
            i--;
        }
    }
}

/// One download buffer shared by the synchronous readbacks. Each of them waits
/// on its own fence before mapping, so the buffer is idle again before the
/// next one records into it; creating one per call cost a driver allocation on
/// every readback, and the photo screen reads back every frame. A one-off
/// large read (a full-window texture) is not kept.
#define MIKUPAN_READBACK_KEEP_MAX (8u * 1024u * 1024u)

static SDL_GPUTransferBuffer* g_readback_transfer = NULL;
static unsigned int g_readback_transfer_size = 0;

static void ReleaseReadbackTransfer(void)
{
    if (g_readback_transfer != NULL)
    {
        SDL_ReleaseGPUTransferBuffer(g_device, g_readback_transfer);
        g_readback_transfer = NULL;
    }

    g_readback_transfer_size = 0;
}

static SDL_GPUTransferBuffer* AcquireReadbackTransfer(unsigned int size)
{
    if (g_readback_transfer != NULL && g_readback_transfer_size >= size)
    {
        return g_readback_transfer;
    }

    ReleaseReadbackTransfer();

    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    info.size = size;
    g_readback_transfer = SDL_CreateGPUTransferBuffer(g_device, &info);
    g_readback_transfer_size = g_readback_transfer != NULL ? size : 0;

    return g_readback_transfer;
}

/// Called once the data has been copied out.
static void DoneWithReadbackTransfer(void)
{
    if (g_readback_transfer_size > MIKUPAN_READBACK_KEEP_MAX)
    {
        ReleaseReadbackTransfer();
    }
}

static GPUBufferEntry g_buffers[MIKUPAN_GPU_MAX_BUFFERS];
static GPUTextureEntry g_textures[MIKUPAN_GPU_MAX_TEXTURES];
static GPUVaoEntry g_vaos[MIKUPAN_GPU_MAX_VAOS];
static GPUPipelineEntry g_pipeline_cache[MIKUPAN_GPU_MAX_PIPELINES];

static unsigned int g_next_buffer_id = 1;
static unsigned int g_next_texture_id = 1;
static unsigned int g_next_vao_id = 1;

static unsigned int g_scene_texture_id =
    0; /* single-sample resolve target (sampled/blitted) */
static unsigned int g_scene_msaa_color_id =
    0; /* multisampled colour target (0 when MSAA off) */
static unsigned int g_scene_depth_id = 0;
static int g_scene_width = 0;
static int g_scene_height = 0;
static int g_scene_msaa = 1; /* actual sample count in use (1,2,4,8) */
static int g_pipeline_scene_msaa = 1;

static unsigned int g_depth_query_texture_id = 0;
static unsigned int g_depth_query_msaa_color_id = 0;
static int g_depth_query_width = 0;
static int g_depth_query_height = 0;
static int g_depth_query_msaa = 1;
static unsigned char *g_depth_query_readback = NULL;
static unsigned int g_depth_query_readback_size = 0;

#define MIKUPAN_DEPTH_QUERY_MAX_REQUESTS 64
#define MIKUPAN_DEPTH_QUERY_MAX_PENDING_BATCHES 4
#define MIKUPAN_DEPTH_QUERY_CACHE_SLOTS 128
#define MIKUPAN_DEPTH_QUERY_CACHE_MAX_AGE 8
/* Readback regions are 64 RGBA8 pixels wide: a 256-byte row pitch is what
 * D3D12 needs to copy straight into the transfer buffer. On drivers without
 * UnrestrictedBufferTextureCopyPitchSupported, narrower rows make SDL go
 * through a temporary buffer that it only copies back during its own
 * command-buffer cleanup, which can run after SDL_QueryGPUFence already
 * reports the fence signalled. */
#define MIKUPAN_DEPTH_QUERY_READ_WIDTH 64
/* Each batch also draws one self-check marker that must always be visible
 * (screen centre, just past the near plane). If the driver never returns it,
 * no marker can be trusted, so visibility falls back to "on screen" instead of
 * reporting every ghost and hint as hidden. */
#define MIKUPAN_DEPTH_QUERY_CANARY_KIND (-1)
/* Out of the last 32 self-checks: this many failures switch to the fallback,
 * and only 32 passes in a row switch back. A broken readback can still land in
 * time now and then, so a single pass must not end the fallback. */
#define MIKUPAN_DEPTH_QUERY_CANARY_FAIL_LIMIT 16

struct MikuPanDepthQueryKey
{
    int kind;
    int object_id;
    int point_index;
};

struct MikuPanDepthQueryCacheEntry
{
    int valid;
    MikuPanDepthQueryKey key;
    int visible;
    Uint64 frame;
};

struct MikuPanDepthQueryRequest
{
    int active;
    MikuPanDepthQueryKey key;
    float world_pos[4];
    float screen_x;
    float screen_y;
};

struct MikuPanDepthQueryPendingEntry
{
    int active;
    MikuPanDepthQueryKey key;
    SDL_GPUTransferBuffer *transfer;
    unsigned int byte_count;
    unsigned int marker_id;
};

struct MikuPanDepthQueryPendingBatch
{
    int active;
    int count;
    SDL_GPUFence *fence;
    Uint64 submitted_frame;
    MikuPanDepthQueryPendingEntry entries[MIKUPAN_DEPTH_QUERY_MAX_REQUESTS];
};

static MikuPanDepthQueryRequest g_depth_query_requests[MIKUPAN_DEPTH_QUERY_MAX_REQUESTS];
static int g_depth_query_request_count = 0;
static MikuPanDepthQueryCacheEntry g_depth_query_cache[MIKUPAN_DEPTH_QUERY_CACHE_SLOTS];
static MikuPanDepthQueryPendingBatch g_depth_query_pending_batches[MIKUPAN_DEPTH_QUERY_MAX_PENDING_BATCHES];
static MikuPanDepthQueryPendingBatch *g_depth_query_submitting_batch = NULL;
static Uint32 g_depth_query_canary_history = 0; /* bit set = failed, newest in bit 0 */
static int g_depth_query_fallback = 0;

static MikuPan_GPUTarget g_target = MIKUPAN_GPU_TARGET_SCENE;
static SDL_GPUTexture* g_target_color = NULL;
static SDL_GPUTexture* g_target_resolve =
    NULL; /* resolve dest when the target is multisampled */
static int g_target_sample_count = 1; /* sample count of the current target */
static SDL_GPUTexture* g_target_depth = NULL;
static SDL_GPUTextureFormat g_target_color_format =
    SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
static SDL_GPUTextureFormat g_target_depth_format =
    SDL_GPU_TEXTUREFORMAT_D24_UNORM;
/* The depth-target format actually supported by this device. D24_UNORM is not
 * universally available (e.g. many Vulkan/AMD drivers on Linux reject it), so
 * it is resolved at init via SDL_GPUTextureSupportsFormat. */
static SDL_GPUTextureFormat g_depth_format = SDL_GPU_TEXTUREFORMAT_D24_UNORM;
static int g_target_width = 0;
static int g_target_height = 0;
static int g_target_clear = 0;
static int g_target_clear_depth = 0;
static int g_target_has_depth = 1;
static int g_target_initialized = 0;
/* The single-sample scene texture is only current after an explicit resolve.
 * Normal scene pass breaks should STORE the MSAA target without resolving;
 * framebuffer reads/copies and final present request a resolve on demand. */
static int g_scene_resolve_dirty = 0;
static int g_scene_resolve_requested = 0;
static int g_scene_resolve_preserve_msaa = 1;
static int g_pass_resolves_scene = 0;

static GPURenderState g_state = {};
static unsigned int g_bound_vao = 0;
static unsigned int g_bound_textures[2] = {0, 0};
static int g_current_shader = -1;
static int g_viewport[4] = {0, 0, 1, 1};
static int g_scissor_enabled = 0;
static SDL_Rect g_scissor = {0, 0, 1, 1};

/*
 * Per-draw state caching. The light (slot 1) and material (slot 2) uniform
 * blocks change far less often than once per draw, but pushing the full blocks
 * for every draw call is a large chunk of the mesh-render CPU cost. Pushed
 * uniform data persists for the lifetime of the command buffer, so we only
 * re-push these when their data actually changes — plus once whenever a new
 * render pass begins, which both re-arms them safely and matches SDL_GPU's
 * per-pass binding reset for the pipeline below. (Slot 0 holds per-object
 * matrices and still must be pushed every draw.)
 */
static int g_light_uniform_dirty = 1;
static int g_material_uniform_dirty = 1;
/* Slot-0 (g_uniforms) push tracking. The vertex stage reads the per-object
 * matrices, which change every mesh; the fragment stage reads only colours,
 * flags, fog and uShadowMatrix. Tracking the two stages separately lets the
 * common mesh path (matrices only) skip the fragment push entirely. */
static int g_vertex_uniform_dirty = 1;
static int g_fragment_uniform_dirty = 1;
static SDL_GPUGraphicsPipeline* g_last_bound_pipeline = NULL;
/// Vertex storage buffer (bone-matrix palette) bound for the next skinned draw.
/// NULL when the current draw is not skinned; the render path sets it before a
/// skinned draw and clears it afterwards.
static SDL_GPUBuffer* g_vertex_storage_buffer = NULL;
static int g_vertex_storage_missing = 0; /* requested, but nothing to bind */

/// Per-draw binding cache. SDL_GPU vertex-buffer and fragment-sampler bindings
/// persist across draws within a pass, so re-issuing identical bindings every
/// draw is pure overhead. Track the last bound set and skip the call when it is
/// unchanged. Both are invalidated at pass begin (a new pass clears bindings).
static SDL_GPUBufferBinding g_last_vertex_buffers[4] = {};
static unsigned int g_last_vertex_buffer_count = 0;
static int g_vertex_binding_valid = 0;

static void BeginTargetPassIfNeeded(void);
static void ResolveSceneTexture(int preserve_msaa);
static SDL_GPUTexture* g_last_sampler_textures[2] = {};
static SDL_GPUSampler* g_last_sampler_samplers[2] = {};
static int g_sampler_binding_valid = 0;
static int g_sampler_nearest_override = 0;
static SDL_GPUBufferBinding g_last_index_buffer = {};
static SDL_GPUIndexElementSize g_last_index_size =
    SDL_GPU_INDEXELEMENTSIZE_32BIT;
static int g_index_binding_valid = 0;

static MikuPan_GPUUniformBlock g_uniforms;
static MikuPan_LightData g_light_data;
static MikuPan_MaterialData g_material_data = {
    .uMatAmbient = {1.0f, 1.0f, 1.0f, 1.0f},
    .uMatDiffuse = {1.0f, 1.0f, 1.0f, 1.0f},
    .uMatSpecular = {0.0f, 0.0f, 0.0f, 1.0f},
    .uMatEmission = {0.0f, 0.0f, 0.0f, 1.0f},
};

extern SDL_GPUShader* MikuPan_GetGPUVertexShader(int idx);
extern SDL_GPUShader* MikuPan_GetGPUFragmentShader(int idx);

extern float WorldView[4][4];
extern float projection[4][4];

static SDL_GPUTextureFormat PickSupportedDepthFormat(void);
static void DestroyDepthQueryTargets(void);
static void PollDepthQueryPendingBatches(void);
static void FlushDepthQueryQueuedRequests(void);
static void ReleaseDepthQueryPendingBatch(MikuPanDepthQueryPendingBatch *batch);
static int EnsureDepthQueryTargets(void);
static void BeginDepthQueryPass(void);
static void RestoreSceneTargetAfterDepthQuery(void);
static void ApplySwapchainParameters(void);

static int CurrentTargetDrawable(void)
{
    return g_cmd != NULL && g_target_color != NULL && g_target_width > 0
           && g_target_height > 0;
}

static int BufferSlotInUse(unsigned int id)
{
    return g_buffers[id].buffer != NULL || g_buffers[id].cpu_data != NULL
           || g_buffers[id].streamed;
}

static unsigned int AllocBufferId(void)
{
    for (unsigned int i = g_next_buffer_id; i < MIKUPAN_GPU_MAX_BUFFERS; i++)
    {
        if (!BufferSlotInUse(i))
        {
            g_next_buffer_id = i + 1;
            return i;
        }
    }
    for (unsigned int i = 1; i < g_next_buffer_id; i++)
    {
        if (!BufferSlotInUse(i))
        {
            g_next_buffer_id = i + 1;
            return i;
        }
    }
    return 0;
}

static unsigned int AllocTextureId(void)
{
    for (unsigned int i = g_next_texture_id; i < MIKUPAN_GPU_MAX_TEXTURES; i++)
    {
        if (g_textures[i].texture == NULL)
        {
            g_next_texture_id = i + 1;
            return i;
        }
    }
    for (unsigned int i = 1; i < g_next_texture_id; i++)
    {
        if (g_textures[i].texture == NULL)
        {
            g_next_texture_id = i + 1;
            return i;
        }
    }
    return 0;
}

static unsigned int AllocVaoId(void)
{
    for (unsigned int i = g_next_vao_id; i < MIKUPAN_GPU_MAX_VAOS; i++)
    {
        if (g_vaos[i].pipeline_type == 0 && i != 0)
        {
            g_next_vao_id = i + 1;
            return i;
        }
    }
    for (unsigned int i = 1; i < g_next_vao_id; i++)
    {
        if (g_vaos[i].pipeline_type == 0)
        {
            g_next_vao_id = i + 1;
            return i;
        }
    }
    return 0;
}

static SDL_GPUSampleCount SampleCountFromMSAA(int msaa)
{
    /* SDL_GPU supports at most 8x; clamp higher UI values (16/32) to 8 rather
     * than falling through to no MSAA. */
    if (msaa >= 8)
    {
        return SDL_GPU_SAMPLECOUNT_8;
    }
    if (msaa >= 4)
    {
        return SDL_GPU_SAMPLECOUNT_4;
    }
    if (msaa >= 2)
    {
        return SDL_GPU_SAMPLECOUNT_2;
    }
    return SDL_GPU_SAMPLECOUNT_1;
}

static SDL_GPUBufferUsageFlags BufferUsageFromKind(MikuPan_GPUBufferKind kind)
{
    switch (kind)
    {
        case MIKUPAN_GPU_BUFFER_INDEX:
            return SDL_GPU_BUFFERUSAGE_INDEX;
        case MIKUPAN_GPU_BUFFER_STORAGE:
            return SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        case MIKUPAN_GPU_BUFFER_VERTEX:
        default:
            return SDL_GPU_BUFFERUSAGE_VERTEX;
    }
}

static SDL_GPUPrimitiveType PrimitiveFromGL(unsigned int mode)
{
    switch (mode)
    {
        case GL_TRIANGLE_STRIP:
            return SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
        case GL_LINES:
            return SDL_GPU_PRIMITIVETYPE_LINELIST;
        case GL_LINE_LOOP:
        case GL_LINE_STRIP:
            return SDL_GPU_PRIMITIVETYPE_LINESTRIP;
        case GL_POINTS:
            return SDL_GPU_PRIMITIVETYPE_POINTLIST;
        case GL_TRIANGLES:
        default:
            return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    }
}

static SDL_GPUCompareOp CompareFromGL(unsigned int func)
{
    switch (func)
    {
        case GL_NEVER:
            return SDL_GPU_COMPAREOP_NEVER;
        case GL_ALWAYS:
            return SDL_GPU_COMPAREOP_ALWAYS;
        case GL_GEQUAL:
            return SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
        case GL_GREATER:
            return SDL_GPU_COMPAREOP_GREATER;
        case GL_LESS:
            return SDL_GPU_COMPAREOP_LESS;
        case GL_EQUAL:
            return SDL_GPU_COMPAREOP_EQUAL;
        case GL_NOTEQUAL:
            return SDL_GPU_COMPAREOP_NOT_EQUAL;
        case GL_LEQUAL:
        default:
            return SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    }
}

static SDL_GPUVertexElementFormat VertexFormatFromSize(int size)
{
    switch (size)
    {
        case 1:
            return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;
        case 2:
            return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
        case 3:
            return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
        case 4:
        default:
            return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    }
}

static unsigned int RenderStateHash(void)
{
    unsigned int h = 2166136261u;
    const unsigned int vals[] = {
        (unsigned int) g_state.depth_test,
        (unsigned int) g_state.depth_write,
        (unsigned int) g_state.compare,
        (unsigned int) g_state.blend,
        (unsigned int) g_state.blend_mode,
        (unsigned int) g_state.cull_mode,
        (unsigned int) g_state.fill_mode,
        (unsigned int) g_state.color_mask,
        (unsigned int) g_state.color_mask_enabled,
        (unsigned int) g_state.depth_bias,
    };
    for (unsigned int i = 0; i < sizeof(vals) / sizeof(vals[0]); i++)
    {
        h ^= vals[i];
        h *= 16777619u;
    }
    return h;
}

static void SetDefaultUniforms(void)
{
    memset(&g_uniforms, 0, sizeof(g_uniforms));
    for (int i = 0; i < 4; i++)
    {
        g_uniforms.model[i * 4 + i] = 1.0f;
        g_uniforms.view[i * 4 + i] = 1.0f;
        g_uniforms.projection[i * 4 + i] = 1.0f;
        g_uniforms.mvp[i * 4 + i] = 1.0f;
        g_uniforms.modelView[i * 4 + i] = 1.0f;
        g_uniforms.viewProj[i * 4 + i] = 1.0f;
        g_uniforms.uShadowMatrix[i * 4 + i] = 1.0f;
        g_uniforms.uWorldClipView[i * 4 + i] = 1.0f;
    }

    g_uniforms.normalMatrix[0] = 1.0f;
    g_uniforms.normalMatrix[5] = 1.0f;
    g_uniforms.normalMatrix[10] = 1.0f;
    g_uniforms.viewNormalMatrix[0] = 1.0f;
    g_uniforms.viewNormalMatrix[5] = 1.0f;
    g_uniforms.viewNormalMatrix[10] = 1.0f;

    g_uniforms.uColor[0] = 1.0f;
    g_uniforms.uColor[1] = 1.0f;
    g_uniforms.uColor[2] = 1.0f;
    g_uniforms.uColor[3] = 1.0f;
    g_uniforms.uTextureSize[0] = 1.0f;
    g_uniforms.uTextureSize[1] = 1.0f;
    g_uniforms.uOutputSize[0] = 1.0f;
    g_uniforms.uOutputSize[1] = 1.0f;
    g_uniforms.uPhotoNegativeContentRect[2] = 1.0f;
    g_uniforms.uPhotoNegativeContentRect[3] = 1.0f;
    g_uniforms.uPhotoNegativeRect[2] = 1.0f;
    g_uniforms.uPhotoNegativeRect[3] = 1.0f;
    g_uniforms.uFramebufferUvScale[0] = 1.0f;
    g_uniforms.uFramebufferUvScale[1] = 1.0f;
    g_uniforms.uFramebufferContentUvMax[0] = 1.0f;
    g_uniforms.uFramebufferContentUvMax[1] = 1.0f;
    g_uniforms.uRenderSize[0] = 1.0f;
    g_uniforms.uRenderSize[1] = 1.0f;
    g_uniforms.uScreenNegative[0] = 0.5f;
    g_uniforms.uScreenNegative[1] = 0.5f;
    g_uniforms.uScreenNegative[2] = 0.5f;
    g_uniforms.uScreenNegative[3] = 0.0f;
    g_uniforms.uScreenNegativeGain[0] = 1.0f;
    g_uniforms.uHdrOutput[0] = 1.0f;
    g_uniforms.uHdrOutput[1] = 1.0f;
    g_uniforms.uParams0[1] = 0.6f;
    g_uniforms.uParams0[2] = 1.0f;
    g_uniforms.uParams0[3] = 1.0f;
    g_uniforms.uParams1[2] = 1.0f;
    g_uniforms.uParams1[3] = 1.0f;
    g_uniforms.uPs2Feedback[2] = 1.0f;
}

static void SetDefaultRenderState(void)
{
    g_state.depth_test = 1;
    g_state.depth_write = 1;
    g_state.compare = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    g_state.blend = 1;
    g_state.blend_mode = MIKUPAN_GPU_BLEND_NORMAL;
    g_state.cull_mode = SDL_GPU_CULLMODE_BACK;
    g_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    g_state.color_mask = SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G
                         | SDL_GPU_COLORCOMPONENT_B | SDL_GPU_COLORCOMPONENT_A;
    g_state.color_mask_enabled = 0;
    g_state.depth_bias = 0;
}

static void CreateFallbackTexture(void)
{
    SDL_GPUTextureCreateInfo tinfo{};
    tinfo.type = SDL_GPU_TEXTURETYPE_2D;
    tinfo.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    tinfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    tinfo.width = 1;
    tinfo.height = 1;
    tinfo.layer_count_or_depth = 1;
    tinfo.num_levels = 1;
    tinfo.sample_count = SDL_GPU_SAMPLECOUNT_1;
    g_fallback_texture = SDL_CreateGPUTexture(g_device, &tinfo);

    SDL_GPUSamplerCreateInfo sinfo{};
    sinfo.min_filter = SDL_GPU_FILTER_LINEAR;
    sinfo.mag_filter = SDL_GPU_FILTER_LINEAR;
    sinfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sinfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sinfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sinfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    g_fallback_sampler = SDL_CreateGPUSampler(g_device, &sinfo);

    if (g_fallback_texture == NULL)
    {
        return;
    }

    const Uint32 white = 0xFFFFFFFFu;
    SDL_GPUTransferBufferCreateInfo tb{};
    tb.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb.size = sizeof(white);
    SDL_GPUTransferBuffer* transfer =
        SDL_CreateGPUTransferBuffer(g_device, &tb);
    if (transfer == NULL)
    {
        return;
    }

    void* mapped = SDL_MapGPUTransferBuffer(g_device, transfer, true);
    if (mapped != NULL)
    {
        memcpy(mapped, &white, sizeof(white));
        SDL_UnmapGPUTransferBuffer(g_device, transfer);
    }

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(g_device);
    SDL_GPUTextureTransferInfo src = {};
    src.transfer_buffer = transfer;
    src.pixels_per_row = 1;
    src.rows_per_layer = 1;
    SDL_GPUTextureRegion dst = {};
    dst.texture = g_fallback_texture;
    dst.w = 1;
    dst.h = 1;
    dst.d = 1;
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(g_device, transfer);
}

int MikuPan_GPUInit(SDL_Window* window, int vsync, int hdr_enabled,
                    const char* gpu_driver, int gpu_debug)
{
    g_window = window;

    const bool debug = gpu_debug ? true : false;
    const char* requested =
        (gpu_driver != NULL && gpu_driver[0] != '\0') ? gpu_driver : NULL;
    g_device =
        SDL_CreateGPUDevice(MIKUPAN_GPU_SHADER_FORMATS, debug, requested);
    if (g_device == NULL && requested != NULL)
    {
        info_log(
            "Could not create SDL_GPU device with driver '%s' (%s), "
            "falling back to automatic selection",
            requested, SDL_GetError());
        g_device = SDL_CreateGPUDevice(MIKUPAN_GPU_SHADER_FORMATS, debug, NULL);
    }

    if (g_device == NULL)
    {
        info_log("Error creating SDL_GPU device: %s", SDL_GetError());
        return 0;
    }

    if (!SDL_ClaimWindowForGPUDevice(g_device, g_window))
    {
        info_log("Error claiming SDL window for SDL_GPU: %s", SDL_GetError());
        SDL_DestroyGPUDevice(g_device);
        g_device = NULL;
        return 0;
    }

    g_depth_format = PickSupportedDepthFormat();
    g_target_depth_format = g_depth_format;
    MikuPan_GPUSetSwapchainOptions(vsync, hdr_enabled);
    CreateFallbackTexture();
    SetDefaultUniforms();
    SetDefaultRenderState();
    return 1;
}

void MikuPan_GPUShutdown(void)
{
    if (g_device != NULL)
    {
        MikuPan_GPUWaitIdle();
        MikuPan_GPUInvalidatePipelines();
        MikuPan_GPUDestroyInternalBuffer();

        for (unsigned int i = 1; i < MIKUPAN_GPU_MAX_TEXTURES; i++)
        {
            MikuPan_GPUReleaseTexture(i);
        }

        for (unsigned int i = 1; i < MIKUPAN_GPU_MAX_BUFFERS; i++)
        {
            MikuPan_GPUReleaseBuffer(i);
        }

        if (g_fallback_sampler != NULL)
        {
            SDL_ReleaseGPUSampler(g_device, g_fallback_sampler);
            g_fallback_sampler = NULL;
        }

        if (g_fallback_texture != NULL)
        {
            SDL_ReleaseGPUTexture(g_device, g_fallback_texture);
            g_fallback_texture = NULL;
        }

        for (int i = 0; i < g_xfer_pool_count; i++)
        {
            if (g_xfer_pool[i].buffer != NULL)
            {
                SDL_ReleaseGPUTransferBuffer(g_device, g_xfer_pool[i].buffer);
            }
        }

        g_xfer_pool_count = 0;

        for (int i = 0; i < g_stream_chunk_count; i++)
        {
            ReleaseStreamChunk(&g_stream_chunks[i]);
        }

        g_stream_chunk_count = 0;
        ReleaseReadbackTransfer();
        SDL_ReleaseWindowFromGPUDevice(g_device, g_window);
        SDL_DestroyGPUDevice(g_device);
    }

    g_device = NULL;
    g_window = NULL;
}

void MikuPan_GPUWaitIdle(void)
{
    if (g_device != NULL)
    {
        SDL_WaitForGPUIdle(g_device);
    }
}

void MikuPan_GPUSetVsync(int vsync)
{
    MikuPan_GPUSetSwapchainOptions(vsync, g_swapchain_hdr_requested);
}

void MikuPan_GPUSetSwapchainOptions(int vsync, int hdr_enabled)
{
    if (g_device == NULL || g_window == NULL)
    {
        return;
    }

    g_swapchain_vsync = vsync ? 1 : 0;
    g_swapchain_hdr_requested = hdr_enabled ? 1 : 0;
    ApplySwapchainParameters();
}

static void ApplySwapchainParameters(void)
{
    SDL_GPUPresentMode present_mode =
        g_swapchain_vsync ? SDL_GPU_PRESENTMODE_VSYNC
                          : SDL_GPU_PRESENTMODE_IMMEDIATE;
    if (!SDL_WindowSupportsGPUPresentMode(g_device, g_window, present_mode))
    {
        present_mode = SDL_GPU_PRESENTMODE_VSYNC;
    }

    SDL_GPUSwapchainComposition composition = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
    if (g_swapchain_hdr_requested
        && SDL_WindowSupportsGPUSwapchainComposition(
               g_device,
               g_window,
               SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR))
    {
        composition = SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR;
    }

    if (!SDL_SetGPUSwapchainParameters(
            g_device, g_window, composition, present_mode))
    {
        info_log("SDL_SetGPUSwapchainParameters failed: %s", SDL_GetError());
        composition = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
        if (!SDL_SetGPUSwapchainParameters(
                g_device, g_window, composition, SDL_GPU_PRESENTMODE_VSYNC))
        {
            info_log("SDL SDR swapchain fallback failed: %s", SDL_GetError());
        }
    }

    g_swapchain_hdr_active =
        composition == SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR;
    g_swapchain_format = SDL_GetGPUSwapchainTextureFormat(g_device, g_window);
}

int MikuPan_GPUIsHdrSwapchainEnabled(void)
{
    return g_swapchain_hdr_active;
}

int MikuPan_GPUSupportsHdrOutput(void)
{
    if (g_device == NULL || g_window == NULL)
    {
        return 0;
    }

    return SDL_WindowSupportsGPUSwapchainComposition(
               g_device,
               g_window,
               SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR)
               ? 1
               : 0;
}

int MikuPan_GPUIsHdrDisplayEnabled(void)
{
    if (g_window == NULL)
    {
        return 0;
    }

    SDL_PropertiesID props = SDL_GetWindowProperties(g_window);
    return SDL_GetBooleanProperty(
               props, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false)
               ? 1
               : 0;
}

float MikuPan_GPUGetHdrSdrWhiteLevel(void)
{
    if (g_window == NULL)
    {
        return 1.0f;
    }

    SDL_PropertiesID props = SDL_GetWindowProperties(g_window);
    float value = SDL_GetFloatProperty(
        props, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 1.0f);
    return value > 0.0f ? value : 1.0f;
}

float MikuPan_GPUGetHdrHeadroom(void)
{
    if (g_window == NULL)
    {
        return 1.0f;
    }

    SDL_PropertiesID props = SDL_GetWindowProperties(g_window);
    float value = SDL_GetFloatProperty(
        props, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 1.0f);
    return value > 1.0f ? value : 1.0f;
}

SDL_GPUDevice* MikuPan_GPUGetDevice(void)
{
    return g_device;
}
SDL_GPUCommandBuffer* MikuPan_GPUGetCommandBuffer(void)
{
    return g_cmd;
}
SDL_GPURenderPass* MikuPan_GPUGetRenderPass(void)
{
    return g_pass;
}
SDL_GPUTextureFormat MikuPan_GPUGetSwapchainFormat(void)
{
    return g_swapchain_format;
}

void MikuPan_GPUBeginFrame(void)
{
    PollDepthQueryPendingBatches();
    g_cmd = SDL_AcquireGPUCommandBuffer(g_device);
    g_pass = NULL;
    g_pass_resolves_scene = 0;
    g_scene_resolve_requested = 0;
    g_scene_resolve_preserve_msaa = 1;
    g_swapchain = NULL;
    g_target_initialized = 0;
    g_gpu_frame++;
    TrimUploadTransferPool();
    TrimStreamChunks();
}

void MikuPan_GPUFlushRenderPass(void)
{
    if (g_pass != NULL)
    {
        MikuPan_PerfRecordRenderPassFlush();
        SDL_EndGPURenderPass(g_pass);
        g_pass = NULL;
        if (g_pass_resolves_scene)
        {
            g_scene_resolve_dirty = 0;
            g_pass_resolves_scene = 0;
        }
    }
}

void MikuPan_GPURequestWindowCapture(MikuPan_GPUWindowCaptureCallback done)
{
    g_window_capture_done = done;
}

/// Create the texture that stands in for the window this frame.
static SDL_GPUTexture* CreateWindowCapture(int width, int height)
{
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = g_swapchain_format;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = (Uint32) width;
    info.height = (Uint32) height;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    g_window_capture_width = width;
    g_window_capture_height = height;
    return SDL_CreateGPUTexture(g_device, &info);
}

static void PresentWindowCapture(void)
{
    SDL_GPUBlitInfo blit = {};
    blit.source.texture = g_window_capture;
    blit.source.w = (Uint32) g_window_capture_width;
    blit.source.h = (Uint32) g_window_capture_height;
    blit.destination.texture = g_swapchain;
    blit.destination.w = blit.source.w;
    blit.destination.h = blit.source.h;
    blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
    blit.filter = SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(g_cmd, &blit);
}

/// Read the captured frame back. Runs after the frame has been submitted.
static void FinishWindowCapture(void)
{
    const int width = g_window_capture_width;
    const int height = g_window_capture_height;
    const unsigned int size = (unsigned int) (width * height * 4);
    const bool bgra = g_swapchain_format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM
                      || g_swapchain_format
                             == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
    MikuPan_GPUWindowCaptureCallback done = g_window_capture_done;
    g_window_capture_done = NULL;

    SDL_GPUTransferBuffer* transfer =
        SDL_GPUTextureFormatTexelBlockSize(g_swapchain_format) == 4
            ? AcquireReadbackTransfer(size) : NULL;
    SDL_GPUCommandBuffer* cmd =
        transfer != NULL ? SDL_AcquireGPUCommandBuffer(g_device) : NULL;
    if (cmd != NULL)
    {
        SDL_GPUTextureRegion src = {};
        src.texture = g_window_capture;
        src.w = (Uint32) width;
        src.h = (Uint32) height;
        src.d = 1;
        SDL_GPUTextureTransferInfo dst = {};
        dst.transfer_buffer = transfer;
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_DownloadFromGPUTexture(copy, &src, &dst);
        SDL_EndGPUCopyPass(copy);

        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        if (fence != NULL)
        {
            SDL_WaitForGPUFences(g_device, true, &fence, 1);
            SDL_ReleaseGPUFence(g_device, fence);
            Uint8* pixels = (Uint8*) SDL_MapGPUTransferBuffer(g_device, transfer,
                                                              false);
            if (pixels != NULL)
            {
                for (unsigned int i = 0; bgra && i < size; i += 4)
                {
                    const Uint8 blue = pixels[i];
                    pixels[i] = pixels[i + 2];
                    pixels[i + 2] = blue;
                }
                done(pixels, width, height);
                SDL_UnmapGPUTransferBuffer(g_device, transfer);
            }
        }
        DoneWithReadbackTransfer();
    }
    else
    {
        info_log("Window capture failed: %s", SDL_GetError());
    }

    SDL_ReleaseGPUTexture(g_device, g_window_capture);
    g_window_capture = NULL;
}

void MikuPan_GPUEndFrame(void)
{
    MikuPan_GPUFlushRenderPass();
    if (g_window_capture != NULL)
    {
        PresentWindowCapture();
    }
    FlushDepthQueryQueuedRequests();
    FlushStreamData();

    if (g_cmd != NULL)
    {
        if (g_depth_query_submitting_batch != NULL &&
             g_depth_query_submitting_batch->count > 0)
        {
            SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(g_cmd);
            if (fence != NULL)
            {
                g_depth_query_submitting_batch->fence = fence;
            }
            else
            {
                ReleaseDepthQueryPendingBatch(g_depth_query_submitting_batch);
            }
            g_depth_query_submitting_batch = NULL;
        }
        else
        {
            SDL_SubmitGPUCommandBuffer(g_cmd);
        }
    }

    if (g_window_capture != NULL)
    {
        FinishWindowCapture();
    }

    g_cmd = NULL;
    g_swapchain = NULL;
}

static void ResolveSceneTexture(int preserve_msaa)
{
    if (g_scene_msaa <= 1
        || !g_scene_resolve_dirty
        || g_scene_texture_id == 0
        || g_scene_msaa_color_id == 0)
    {
        return;
    }

    if (g_target != MIKUPAN_GPU_TARGET_SCENE)
    {
        return;
    }

    /* The resolve store-op is fixed when a render pass starts. End any active
     * scene pass as STORE-only, then open a no-draw pass whose only job is to
     * resolve the stored MSAA texture into the single-sample scene texture. */
    MikuPan_GPUFlushRenderPass();

    if (g_target != MIKUPAN_GPU_TARGET_SCENE || g_target_resolve == NULL
        || g_target_color == NULL)
    {
        return;
    }

    g_scene_resolve_requested = 1;
    g_scene_resolve_preserve_msaa = preserve_msaa != 0;
    BeginTargetPassIfNeeded();
    MikuPan_GPUFlushRenderPass();
}

void MikuPan_GPUResolveSceneForSampling(void)
{
    ResolveSceneTexture(1);
}

void MikuPan_GPUResolveSceneForPresent(void)
{
    ResolveSceneTexture(0);
}

static GPUTextureEntry* TextureEntry(unsigned int id)
{
    if (id == 0 || id >= MIKUPAN_GPU_MAX_TEXTURES)
    {
        return NULL;
    }

    if (g_textures[id].texture == NULL)
    {
        return NULL;
    }

    return &g_textures[id];
}

static GPUBufferEntry* BufferEntry(unsigned int id)
{
    if (id == 0 || id >= MIKUPAN_GPU_MAX_BUFFERS)
    {
        return NULL;
    }

    if (!BufferSlotInUse(id))
    {
        return NULL;
    }

    return &g_buffers[id];
}

static SDL_GPUTextureFormat PickSupportedDepthFormat(void)
{
    const SDL_GPUTextureFormat candidates[] = {
        SDL_GPU_TEXTUREFORMAT_D24_UNORM,
        SDL_GPU_TEXTUREFORMAT_D32_FLOAT,
        SDL_GPU_TEXTUREFORMAT_D16_UNORM,
    };

    for (unsigned int i = 0; i < sizeof(candidates) / sizeof(candidates[0]);
         i++)
    {
        if (SDL_GPUTextureSupportsFormat(
                g_device, candidates[i], SDL_GPU_TEXTURETYPE_2D,
                SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET))
        {
            return candidates[i];
        }
    }

    /* D16_UNORM is guaranteed to be supported by SDL_GPU. */
    return SDL_GPU_TEXTUREFORMAT_D16_UNORM;
}

static void CreateDepthTexture(int width, int height)
{
    if (g_scene_depth_id != 0)
    {
        MikuPan_GPUReleaseTexture(g_scene_depth_id);
        g_scene_depth_id = 0;
    }

    unsigned int id = AllocTextureId();

    if (id == 0)
    {
        return;
    }

    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = g_depth_format;
    info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    info.width = (Uint32) width;
    info.height = (Uint32) height;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    /* Depth must be multisampled to match the MSAA colour target. */
    info.sample_count = SampleCountFromMSAA(g_scene_msaa);
    g_textures[id].texture = SDL_CreateGPUTexture(g_device, &info);

    if (g_textures[id].texture == NULL)
    {
        /* The device does not support a multisampled depth target at this
         * sample count. Leave g_scene_depth_id at 0 so the caller can detect
         * the failure and step MSAA down. */
        info_log("Depth texture creation failed (%dx MSAA): %s", g_scene_msaa,
                 SDL_GetError());
        MikuPan_GPUReleaseTexture(id);
        g_scene_depth_id = 0;
        return;
    }

    g_textures[id].width = width;
    g_textures[id].height = height;
    g_textures[id].format = info.format;
    g_textures[id].usage = info.usage;
    g_scene_depth_id = id;
}

unsigned int MikuPan_GPUCreateDepthTexture(int width, int height)
{
    unsigned int id = AllocTextureId();

    if (id == 0)
    {
        return 0;
    }

    SDL_GPUTextureCreateInfo info = {};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = g_depth_format;
    info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    info.width = (Uint32) width;
    info.height = (Uint32) height;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;

    g_textures[id].texture = SDL_CreateGPUTexture(g_device, &info);

    if (g_textures[id].texture == NULL)
    {
        info_log("Depth texture creation failed: %s", SDL_GetError());
        MikuPan_GPUReleaseTexture(id);
        return 0;
    }

    g_textures[id].width = width;
    g_textures[id].height = height;
    g_textures[id].format = info.format;
    g_textures[id].usage = info.usage;
    return id;
}

static unsigned int CreateMsaaColorTexture(int width, int height,
                                           SDL_GPUSampleCount sample_count)
{
    unsigned int id = AllocTextureId();

    if (id == 0)
    {
        return 0;
    }

    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    info.width = (Uint32) width;
    info.height = (Uint32) height;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = sample_count;
    g_textures[id].texture = SDL_CreateGPUTexture(g_device, &info);
    g_textures[id].width = width;
    g_textures[id].height = height;
    g_textures[id].format = info.format;
    g_textures[id].usage = info.usage;

    if (g_textures[id].texture == NULL)
    {
        info_log("MSAA colour texture creation failed: %s", SDL_GetError());
        MikuPan_GPUReleaseTexture(id);
        return 0;
    }

    return id;
}

static int DepthQueryKeysEqual(const MikuPanDepthQueryKey *a,
                               const MikuPanDepthQueryKey *b)
{
    return a->kind == b->kind
        && a->object_id == b->object_id
        && a->point_index == b->point_index;
}

static void ResetDepthQueryQueue(void)
{
    memset(g_depth_query_requests, 0, sizeof(g_depth_query_requests));
    memset(g_depth_query_cache, 0, sizeof(g_depth_query_cache));
    g_depth_query_request_count = 0;
    g_depth_query_submitting_batch = NULL;

    for (int i = 0; i < MIKUPAN_DEPTH_QUERY_MAX_PENDING_BATCHES; i++)
    {
        MikuPanDepthQueryPendingBatch *batch =
            &g_depth_query_pending_batches[i];
        if (batch->fence != NULL)
        {
            SDL_ReleaseGPUFence(g_device, batch->fence);
        }

        for (int j = 0; j < batch->count; j++)
        {
            if (batch->entries[j].transfer != NULL)
            {
                SDL_ReleaseGPUTransferBuffer(g_device,
                                             batch->entries[j].transfer);
            }
        }
    }

    memset(g_depth_query_pending_batches, 0,
           sizeof(g_depth_query_pending_batches));
}

static MikuPanDepthQueryCacheEntry*
FindDepthQueryCache(const MikuPanDepthQueryKey *key)
{
    for (int i = 0; i < MIKUPAN_DEPTH_QUERY_CACHE_SLOTS; i++)
    {
        MikuPanDepthQueryCacheEntry *entry = &g_depth_query_cache[i];
        if (entry->valid && DepthQueryKeysEqual(&entry->key, key))
        {
            return entry;
        }
    }

    return NULL;
}

static MikuPanDepthQueryCacheEntry*
AllocDepthQueryCache(const MikuPanDepthQueryKey *key)
{
    MikuPanDepthQueryCacheEntry *oldest = NULL;

    for (int i = 0; i < MIKUPAN_DEPTH_QUERY_CACHE_SLOTS; i++)
    {
        MikuPanDepthQueryCacheEntry *entry = &g_depth_query_cache[i];
        if (!entry->valid)
        {
            oldest = entry;
            break;
        }
        if (oldest == NULL || entry->frame < oldest->frame)
        {
            oldest = entry;
        }
    }

    if (oldest != NULL)
    {
        memset(oldest, 0, sizeof(*oldest));
        oldest->valid = 1;
        oldest->key = *key;
    }

    return oldest;
}

static void SetDepthQueryCache(const MikuPanDepthQueryKey *key, int visible,
                               Uint64 frame)
{
    MikuPanDepthQueryCacheEntry *entry = FindDepthQueryCache(key);
    if (entry == NULL)
    {
        entry = AllocDepthQueryCache(key);
    }

    if (entry != NULL && frame >= entry->frame)
    {
        entry->visible = visible != 0;
        entry->frame = frame;
    }
}

static int GetDepthQueryCacheResult(const MikuPanDepthQueryKey *key)
{
    MikuPanDepthQueryCacheEntry *entry = FindDepthQueryCache(key);
    if (entry == NULL)
    {
        return MIKUPAN_GPU_DEPTH_QUERY_PENDING;
    }

    if (g_gpu_frame - entry->frame > MIKUPAN_DEPTH_QUERY_CACHE_MAX_AGE)
    {
        return MIKUPAN_GPU_DEPTH_QUERY_PENDING;
    }

    return entry->visible != 0;
}

static MikuPanDepthQueryPendingBatch *AllocDepthQueryPendingBatch(void)
{
    for (int i = 0; i < MIKUPAN_DEPTH_QUERY_MAX_PENDING_BATCHES; i++)
    {
        if (!g_depth_query_pending_batches[i].active)
        {
            memset(&g_depth_query_pending_batches[i], 0,
                   sizeof(g_depth_query_pending_batches[i]));
            g_depth_query_pending_batches[i].active = 1;
            return &g_depth_query_pending_batches[i];
        }
    }

    return NULL;
}

static void ReleaseDepthQueryPendingBatch(MikuPanDepthQueryPendingBatch *batch)
{
    if (batch == NULL)
    {
        return;
    }

    if (batch->fence != NULL)
    {
        SDL_ReleaseGPUFence(g_device, batch->fence);
    }

    for (int i = 0; i < batch->count; i++)
    {
        if (batch->entries[i].transfer != NULL)
        {
            SDL_ReleaseGPUTransferBuffer(g_device, batch->entries[i].transfer);
        }
    }

    memset(batch, 0, sizeof(*batch));
}

// MSAA resolves scale RGB and alpha by coverage; decode their ratio.
static unsigned int DepthQueryMarkerId(const unsigned char *pixel)
{
    const unsigned int alpha = pixel[3];
    if (alpha == 0)
    {
        return MIKUPAN_DEPTH_QUERY_MAX_REQUESTS;
    }
    unsigned int id = 0;
    for (unsigned int channel = 0; channel < 3; channel++)
    {
        const unsigned int level = (pixel[channel] * 3u + alpha / 2u) / alpha;
        if (level > 3u)
        {
            return MIKUPAN_DEPTH_QUERY_MAX_REQUESTS;
        }
        id |= level << (channel * 2u);
    }
    return id;
}

static void DepthQueryReportFailure(const char *reason)
{
    static Uint64 last_frame = 0;
    static int reported = 0;
    if (!reported || g_gpu_frame - last_frame >= 120)
    {
        info_log("GPU depth query: %s; no new visibility result", reason);
        last_frame = g_gpu_frame;
        reported = 1;
    }
}

static int DepthQueryTransferVisible(const MikuPanDepthQueryPendingEntry *entry)
{
    int visible = -1;

    if (entry == NULL || entry->transfer == NULL || entry->byte_count == 0)
    {
        return -1;
    }

    void *mapped = SDL_MapGPUTransferBuffer(g_device, entry->transfer, false);
    if (mapped != NULL)
    {
        visible = 0;
        const unsigned char *bytes = (const unsigned char *)mapped;
        const unsigned int count = entry->byte_count / 4u;
        for (unsigned int i = 0; i < count; i++)
        {
            const unsigned char *p = &bytes[i * 4u];
            if (DepthQueryMarkerId(p) == entry->marker_id)
            {
                visible = 1;
                break;
            }
        }
        SDL_UnmapGPUTransferBuffer(g_device, entry->transfer);
    }

    return visible;
}

static void DepthQueryRecordCanary(int visible)
{
    g_depth_query_canary_history =
        (g_depth_query_canary_history << 1) | (visible > 0 ? 0u : 1u);

    int failures = 0;
    for (Uint32 bits = g_depth_query_canary_history; bits != 0; bits >>= 1)
    {
        failures += (int)(bits & 1u);
    }

    if (!g_depth_query_fallback
        && failures >= MIKUPAN_DEPTH_QUERY_CANARY_FAIL_LIMIT)
    {
        g_depth_query_fallback = 1;
        info_log("GPU depth query: the always-visible self-check marker was "
                 "missing in %d of the last 32 batches on %s (msaa %d); ghosts "
                 "and hints fall back to on-screen visibility",
                 failures, SDL_GetGPUDeviceDriver(g_device),
                 g_depth_query_msaa);
    }
    else if (g_depth_query_fallback && failures == 0)
    {
        g_depth_query_fallback = 0;
        info_log("GPU depth query: self-check passed 32 batches in a row; "
                 "using GPU visibility results again");
    }
}

static void PollDepthQueryPendingBatches(void)
{
    for (int i = 0; i < MIKUPAN_DEPTH_QUERY_MAX_PENDING_BATCHES; i++)
    {
        MikuPanDepthQueryPendingBatch *batch = &g_depth_query_pending_batches[i];
        if (!batch->active || batch->fence == NULL)
        {
            continue;
        }

        if (!SDL_QueryGPUFence(g_device, batch->fence))
        {
            continue;
        }

        /* The fence is signalled, so this returns at once. It also runs the
         * backend's cleanup of finished command buffers, which is where D3D12
         * copies a realigned texture download into the transfer buffer;
         * SDL_QueryGPUFence alone does not, and the buffer would still read
         * as zeros (every marker "hidden"). */
        SDL_WaitForGPUFences(g_device, true, &batch->fence, 1);

        for (int j = 0; j < batch->count; j++)
        {
            MikuPanDepthQueryPendingEntry *entry = &batch->entries[j];
            if (entry->active)
            {
                const int visible = DepthQueryTransferVisible(entry);
                if (entry->key.kind == MIKUPAN_DEPTH_QUERY_CANARY_KIND)
                {
                    DepthQueryRecordCanary(visible);
                }
                else if (visible >= 0)
                {
                    SetDepthQueryCache(&entry->key, visible, batch->submitted_frame);
                }
                else
                {
                    DepthQueryReportFailure("readback mapping failed");
                }
            }
        }

        ReleaseDepthQueryPendingBatch(batch);
    }
}

static void DestroyDepthQueryTargets(void)
{
    ResetDepthQueryQueue();

    if (g_depth_query_texture_id != 0)
    {
        MikuPan_GPUReleaseTexture(g_depth_query_texture_id);
        g_depth_query_texture_id = 0;
    }

    if (g_depth_query_msaa_color_id != 0)
    {
        MikuPan_GPUReleaseTexture(g_depth_query_msaa_color_id);
        g_depth_query_msaa_color_id = 0;
    }

    if (g_depth_query_readback != NULL)
    {
        free(g_depth_query_readback);
        g_depth_query_readback = NULL;
    }

    g_depth_query_readback_size = 0;
    g_depth_query_width = 0;
    g_depth_query_height = 0;
    g_depth_query_msaa = 1;
}

static int EnsureDepthQueryTargets(void)
{
    if (g_scene_width <= 0 || g_scene_height <= 0 || g_scene_depth_id == 0)
    {
        return 0;
    }

    if (g_depth_query_texture_id != 0
        && g_depth_query_width == g_scene_width
        && g_depth_query_height == g_scene_height
        && g_depth_query_msaa == g_scene_msaa)
    {
        return 1;
    }

    DestroyDepthQueryTargets();

    g_depth_query_texture_id =
        MikuPan_GPUCreateRenderTextureRGBA8(g_scene_width, g_scene_height);
    if (g_depth_query_texture_id == 0)
    {
        return 0;
    }

    if (g_scene_msaa > 1)
    {
        g_depth_query_msaa_color_id = CreateMsaaColorTexture(
            g_scene_width, g_scene_height, SampleCountFromMSAA(g_scene_msaa));
        if (g_depth_query_msaa_color_id == 0)
        {
            DestroyDepthQueryTargets();
            return 0;
        }
    }

    const unsigned int readback_size =
        (unsigned int)g_scene_width * (unsigned int)g_scene_height * 4u;
    g_depth_query_readback = (unsigned char *)malloc(readback_size);
    if (g_depth_query_readback == NULL)
    {
        DestroyDepthQueryTargets();
        return 0;
    }

    g_depth_query_readback_size = readback_size;
    g_depth_query_width = g_scene_width;
    g_depth_query_height = g_scene_height;
    g_depth_query_msaa = g_scene_msaa;
    return 1;
}

static void BeginDepthQueryPass(void)
{
    GPUTextureEntry *resolve = TextureEntry(g_depth_query_texture_id);
    GPUTextureEntry *msaa = TextureEntry(g_depth_query_msaa_color_id);
    GPUTextureEntry *depth = TextureEntry(g_scene_depth_id);

    if (resolve == NULL || depth == NULL)
    {
        return;
    }

    MikuPan_GPUFlushRenderPass();

    g_target = MIKUPAN_GPU_TARGET_SCREEN_COPY;
    g_target_color = (g_scene_msaa > 1 && msaa != NULL) ? msaa->texture : resolve->texture;
    g_target_resolve = (g_scene_msaa > 1) ? resolve->texture : NULL;
    g_target_depth = depth->texture;
    g_target_color_format = resolve->format;
    g_target_depth_format = depth->format;
    g_target_width = resolve->width;
    g_target_height = resolve->height;
    g_target_has_depth = 1;
    g_target_sample_count = g_scene_msaa;
    g_target_initialized = 1;
    g_target_clear = 0;
    g_target_clear_depth = 0;

    SDL_GPUColorTargetInfo color = {};
    color.texture = g_target_color;
    color.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f};
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.cycle = false;

    if (g_target_resolve != NULL)
    {
        color.store_op = SDL_GPU_STOREOP_RESOLVE_AND_STORE;
        color.resolve_texture = g_target_resolve;
    }
    else
    {
        color.store_op = SDL_GPU_STOREOP_STORE;
    }

    SDL_GPUDepthStencilTargetInfo depth_target = {};
    depth_target.texture = g_target_depth;
    depth_target.clear_depth = 1.0f;
    depth_target.load_op = SDL_GPU_LOADOP_LOAD;
    depth_target.store_op = SDL_GPU_STOREOP_STORE;
    depth_target.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depth_target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    depth_target.clear_stencil = 0;

    g_pass = SDL_BeginGPURenderPass(g_cmd, &color, 1, &depth_target);
    g_pass_resolves_scene = 0;
    if (g_pass == NULL)
    {
        info_log("SDL_BeginGPURenderPass depth query failed: %s", SDL_GetError());
        return;
    }

    g_last_bound_pipeline = NULL;
    g_light_uniform_dirty = 1;
    g_material_uniform_dirty = 1;
    g_vertex_uniform_dirty = 1;
    g_fragment_uniform_dirty = 1;
    g_vertex_binding_valid = 0;
    g_sampler_binding_valid = 0;
    g_index_binding_valid = 0;

    g_viewport[0] = 0;
    g_viewport[1] = 0;
    g_viewport[2] = g_target_width;
    g_viewport[3] = g_target_height;
    SDL_GPUViewport vp = {
        0.0f, 0.0f,
        (float)g_target_width,
        (float)g_target_height,
        0.0f, 1.0f};
    SDL_SetGPUViewport(g_pass, &vp);

    g_scissor_enabled = 0;
    SDL_Rect sc = {0, 0, g_target_width, g_target_height};
    SDL_SetGPUScissor(g_pass, &sc);
}

static void RestoreSceneTargetAfterDepthQuery(void)
{
    MikuPan_GPUSetTarget(MIKUPAN_GPU_TARGET_SCENE, 0);
    MikuPan_GPUSetViewport(0, 0, g_scene_width > 0 ? g_scene_width : 1,
                           g_scene_height > 0 ? g_scene_height : 1);
    MikuPan_GPUDisableScissor();
}

void MikuPan_GPUCreateInternalBuffer(int width, int height, int msaa)
{
    if (width <= 0 || height <= 0)
    {
        return;
    }

    MikuPan_GPUDestroyInternalBuffer();
    g_scene_resolve_dirty = 0;
    g_scene_resolve_requested = 0;
    g_scene_resolve_preserve_msaa = 1;
    g_pass_resolves_scene = 0;

    /* Clamp the requested MSAA to a sample count the colour target supports,
     * stepping down toward 1x. The depth-stencil format is deliberately NOT
     * probed here: SDL's D3D12 backend implements SupportsSampleCount for depth
     * formats by querying multisample quality levels with the depth *read*
     * format (D24_UNORM -> R24_UNORM_X8_TYPELESS), which D3D12 reports as
     * unsupported, so probing depth would force MSAA off on D3D12 even though
     * multisampled depth targets work fine. The multisampled depth allocation
     * is verified after creation instead (see below), which is correct on every
     * backend. */
    SDL_GPUSampleCount sc = SampleCountFromMSAA(msaa);
    while (sc != SDL_GPU_SAMPLECOUNT_1
           && !SDL_GPUTextureSupportsSampleCount(
               g_device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, sc))
    {
        sc = (sc == SDL_GPU_SAMPLECOUNT_8)   ? SDL_GPU_SAMPLECOUNT_4
             : (sc == SDL_GPU_SAMPLECOUNT_4) ? SDL_GPU_SAMPLECOUNT_2
                                             : SDL_GPU_SAMPLECOUNT_1;
    }

    g_scene_msaa = (sc == SDL_GPU_SAMPLECOUNT_8)   ? 8
                   : (sc == SDL_GPU_SAMPLECOUNT_4) ? 4
                   : (sc == SDL_GPU_SAMPLECOUNT_2) ? 2
                                                   : 1;

    g_scene_texture_id = MikuPan_GPUCreateRenderTextureRGBA8(width, height);

    if (g_scene_msaa > 1)
    {
        g_scene_msaa_color_id = CreateMsaaColorTexture(width, height, sc);

        if (g_scene_msaa_color_id == 0)
        {
            g_scene_msaa = 1;
        }
    }

    CreateDepthTexture(width, height);

    /* The multisampled depth target genuinely failed to allocate: this device
     * does not support MSAA depth at this sample count. Drop the MSAA colour
     * target and fall back to single-sample so the scene still renders, then
     * recreate the depth target to match. */
    if (g_scene_msaa > 1 && g_scene_depth_id == 0)
    {
        if (g_scene_msaa_color_id != 0)
        {
            MikuPan_GPUReleaseTexture(g_scene_msaa_color_id);
            g_scene_msaa_color_id = 0;
        }
        g_scene_msaa = 1;
        CreateDepthTexture(width, height);
    }

    g_scene_width = width;
    g_scene_height = height;

    if (g_scene_msaa != g_pipeline_scene_msaa)
    {
        MikuPan_GPUInvalidatePipelines();
        g_pipeline_scene_msaa = g_scene_msaa;
    }
}

void MikuPan_GPUDestroyInternalBuffer(void)
{
    DestroyDepthQueryTargets();
    if (g_scene_texture_id != 0)
    {
        MikuPan_GPUReleaseTexture(g_scene_texture_id);
        g_scene_texture_id = 0;
    }

    if (g_scene_msaa_color_id != 0)
    {
        MikuPan_GPUReleaseTexture(g_scene_msaa_color_id);
        g_scene_msaa_color_id = 0;
    }

    if (g_scene_depth_id != 0)
    {
        MikuPan_GPUReleaseTexture(g_scene_depth_id);
        g_scene_depth_id = 0;
    }

    g_scene_width = 0;
    g_scene_height = 0;
    g_scene_msaa = 1;
    g_scene_resolve_dirty = 0;
    g_scene_resolve_requested = 0;
    g_scene_resolve_preserve_msaa = 1;
    g_pass_resolves_scene = 0;
}

unsigned int MikuPan_GPUGetSceneTextureId(void)
{
    return g_scene_texture_id;
}

unsigned int MikuPan_GPUGetSceneWidth(void)
{
    return (unsigned int) g_scene_width;
}

unsigned int MikuPan_GPUGetSceneHeight(void)
{
    return (unsigned int) g_scene_height;
}

int MikuPan_GPUGetSceneMSAA(void)
{
    return g_scene_msaa;
}

unsigned int MikuPan_GPUCreateBuffer(unsigned int size,
                                     MikuPan_GPUBufferKind kind)
{
    unsigned int id = AllocBufferId();

    if (id == 0 || size == 0)
    {
        return 0;
    }

    SDL_GPUBufferCreateInfo info = {};
    info.usage = BufferUsageFromKind(kind);
    info.size = size;
    g_buffers[id].buffer = SDL_CreateGPUBuffer(g_device, &info);
    g_buffers[id].size = size;
    g_buffers[id].kind = kind;
    if (g_buffers[id].buffer == NULL)
    {
        info_log("SDL_CreateGPUBuffer failed: %s", SDL_GetError());
        memset(&g_buffers[id], 0, sizeof(g_buffers[id]));
        return 0;
    }
    return id;
}

unsigned int MikuPan_GPUCreateStreamBuffer(MikuPan_GPUBufferKind kind)
{
    unsigned int id = AllocBufferId();
    if (id == 0)
    {
        return 0;
    }
    g_buffers[id].streamed = 1;
    g_buffers[id].kind = kind;
    return id;
}

unsigned int MikuPan_GPUCreateUniformCPUBuffer(unsigned int size)
{
    unsigned int id = AllocBufferId();
    if (id == 0 || size == 0)
    {
        return 0;
    }
    g_buffers[id].cpu_data = calloc(1, size);
    g_buffers[id].size = size;
    g_buffers[id].kind = MIKUPAN_GPU_BUFFER_UNIFORM_CPU;
    return id;
}

void MikuPan_GPUReleaseBuffer(unsigned int id)
{
    if (id == 0 || id >= MIKUPAN_GPU_MAX_BUFFERS)
    {
        return;
    }
    if (g_buffers[id].buffer != NULL)
    {
        SDL_ReleaseGPUBuffer(g_device, g_buffers[id].buffer);
    }
    free(g_buffers[id].cpu_data);
    memset(&g_buffers[id], 0, sizeof(g_buffers[id]));
}

unsigned int MikuPan_GPUGetLiveBufferCount(void)
{
    unsigned int count = 0;
    for (unsigned int i = 1; i < MIKUPAN_GPU_MAX_BUFFERS; i++)
    {
        if (BufferSlotInUse(i))
        {
            count++;
        }
    }
    return count;
}

unsigned int MikuPan_GPUGetFreeBufferSlotCount(void)
{
    return (MIKUPAN_GPU_MAX_BUFFERS - 1) - MikuPan_GPUGetLiveBufferCount();
}

unsigned int MikuPan_GPUGetMaxBufferCount(void)
{
    return MIKUPAN_GPU_MAX_BUFFERS - 1;
}

void MikuPan_GPUUploadBuffer(unsigned int id, unsigned int size,
                             const void* data)
{
    GPUBufferEntry* entry = BufferEntry(id);
    if (entry == NULL || data == NULL || size == 0)
    {
        return;
    }

    if (entry->streamed)
    {
        MikuPan_PerfRecordGpuUpload(id, size, 0, 0);
        entry->upload_failed = !StreamData(entry->kind, data, size,
                                           &entry->stream_buffer,
                                           &entry->stream_offset);
        if (entry->upload_failed)
        {
            info_log("Streaming %u bytes failed: %s", size, SDL_GetError());
        }
        entry->stream_frame = g_gpu_frame;
        return;
    }

    if (entry->buffer == NULL)
    {
        return;
    }

    /* Cleared once the new contents are on their way. Until then nothing may
     * draw from this buffer: the old contents belong to a different mesh. */
    entry->upload_failed = 1;

    int grew = 0;
    if (size > entry->size)
    {
        SDL_GPUBufferCreateInfo info = {};
        info.usage = BufferUsageFromKind(entry->kind);
        info.size = size;
        SDL_GPUBuffer* grown = SDL_CreateGPUBuffer(g_device, &info);
        if (grown == NULL)
        {
            info_log("Growing a buffer to %u bytes failed: %s", size,
                     SDL_GetError());
            return;
        }
        SDL_ReleaseGPUBuffer(g_device, entry->buffer);
        entry->buffer = grown;
        entry->size = size;
        grew = 1;
    }

    int flushed_render_pass = g_pass != NULL;
    MikuPan_PerfRecordGpuUpload(id, size, grew, flushed_render_pass);
    MikuPan_GPUFlushRenderPass();

    SDL_GPUTransferBuffer* transfer = AcquireUploadTransfer(size);
    if (transfer == NULL)
    {
        info_log("AcquireUploadTransfer failed: %s", SDL_GetError());
        return;
    }

    void* mapped = SDL_MapGPUTransferBuffer(g_device, transfer, true);
    if (mapped == NULL)
    {
        info_log("Mapping a %u byte upload failed: %s", size, SDL_GetError());
        return;
    }
    memcpy(mapped, data, size);
    SDL_UnmapGPUTransferBuffer(g_device, transfer);

    SDL_GPUTransferBufferLocation src = {};
    src.transfer_buffer = transfer;
    src.offset = 0;
    SDL_GPUBufferRegion dst = {};
    dst.buffer = entry->buffer;
    dst.offset = 0;
    dst.size = size;

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(g_cmd);
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);
    entry->upload_failed = 0;
}

void MikuPan_GPUUpdateUniformCPUBuffer(unsigned int id, unsigned int size,
                                       const void* data)
{
    GPUBufferEntry* entry = BufferEntry(id);
    if (entry == NULL || entry->cpu_data == NULL || data == NULL)
    {
        return;
    }
    if (size > entry->size)
    {
        size = entry->size;
    }
    memcpy(entry->cpu_data, data, size);
    if (size == sizeof(MikuPan_LightData))
    {
        memcpy(&g_light_data, data, size);
        g_light_uniform_dirty = 1;
    }
    else if (size == sizeof(MikuPan_MaterialData))
    {
        memcpy(&g_material_data, data, size);
        g_material_uniform_dirty = 1;
    }
}

/// Where draws should read a buffer's contents from, or 0 if it has none to
/// draw this frame.
static int ResolveBufferBinding(const GPUBufferEntry* entry,
                                SDL_GPUBufferBinding* out)
{
    if (entry == NULL || entry->upload_failed)
    {
        return 0;
    }
    if (entry->streamed)
    {
        if (entry->stream_buffer == NULL || entry->stream_frame != g_gpu_frame)
        {
            return 0;
        }
        out->buffer = entry->stream_buffer;
        out->offset = entry->stream_offset;
        return 1;
    }
    out->buffer = entry->buffer;
    out->offset = 0;
    return entry->buffer != NULL;
}

int MikuPan_GPUIsBufferDrawable(unsigned int id)
{
    SDL_GPUBufferBinding binding = {};
    return ResolveBufferBinding(BufferEntry(id), &binding);
}

void MikuPan_GPUSetVertexStorageBuffer(unsigned int buffer_id)
{
    SDL_GPUBufferBinding binding = {};
    g_vertex_storage_missing =
        buffer_id != 0
        && !ResolveBufferBinding(BufferEntry(buffer_id), &binding);
    g_vertex_storage_buffer = binding.buffer;
}

static SDL_GPUSampler* CreateSampler(int repeat, int mipmaps, int nearest)
{
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter = nearest ? SDL_GPU_FILTER_NEAREST : SDL_GPU_FILTER_LINEAR;
    info.mag_filter = nearest ? SDL_GPU_FILTER_NEAREST : SDL_GPU_FILTER_LINEAR;
    info.mipmap_mode = mipmaps && !nearest ? SDL_GPU_SAMPLERMIPMAPMODE_LINEAR
                                           : SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    info.address_mode_u = repeat ? SDL_GPU_SAMPLERADDRESSMODE_REPEAT
                                 : SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = repeat ? SDL_GPU_SAMPLERADDRESSMODE_REPEAT
                                 : SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.max_lod = mipmaps ? 1000.0f : 0.0f;
    return SDL_CreateGPUSampler(g_device, &info);
}

static unsigned int CreateTexture(int width, int height,
                                  SDL_GPUTextureFormat format,
                                  SDL_GPUTextureUsageFlags usage, int repeat,
                                  int mipmaps)
{
    unsigned int id = AllocTextureId();
    if (id == 0)
    {
        return 0;
    }

    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = usage;
    info.width = (Uint32) width;
    info.height = (Uint32) height;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;
    g_textures[id].texture = SDL_CreateGPUTexture(g_device, &info);
    g_textures[id].sampler = CreateSampler(repeat, mipmaps, 0);
    g_textures[id].sampler_nearest = CreateSampler(repeat, mipmaps, 1);
    g_textures[id].width = width;
    g_textures[id].height = height;
    g_textures[id].format = format;
    g_textures[id].usage = usage;
    if (g_textures[id].texture == NULL)
    {
        info_log("SDL_CreateGPUTexture failed: %s", SDL_GetError());
        MikuPan_GPUReleaseTexture(id);
        return 0;
    }
    return id;
}

unsigned int MikuPan_GPUCreateTextureFromSurface(SDL_Surface* surface)
{
    unsigned int id = CreateTexture(surface->w, surface->h,
                                    SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                    SDL_GPU_TEXTUREUSAGE_SAMPLER, 1, 0);

    if (id != 0)
    {
        MikuPan_GPUUploadTextureRGBA8(id, surface->w, surface->h,
                                      surface->pixels, surface->pitch);
    }

    return id;
}

unsigned int MikuPan_GPUCreateTextureRGBA8(int width, int height,
                                           const void* pixels, int pitch,
                                           int repeat, int mipmaps)
{
    unsigned int id =
        CreateTexture(width, height, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                      SDL_GPU_TEXTUREUSAGE_SAMPLER, repeat, mipmaps);
    if (id != 0 && pixels != NULL)
    {
        MikuPan_GPUUploadTextureRGBA8(id, width, height, pixels, pitch);
    }
    return id;
}

unsigned int MikuPan_GPUCreateTextureR8Target(int width, int height)
{
    return CreateTexture(
        width, height, SDL_GPU_TEXTUREFORMAT_R8_UNORM,
        SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, 0, 0);
}

unsigned int MikuPan_GPUCreateRenderTextureRGBA8(int width, int height)
{
    return CreateTexture(
        width, height, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
        SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, 0, 0);
}

void MikuPan_GPUReleaseTexture(unsigned int id)
{
    if (id == 0 || id >= MIKUPAN_GPU_MAX_TEXTURES)
    {
        return;
    }
    if (g_textures[id].sampler != NULL)
    {
        SDL_ReleaseGPUSampler(g_device, g_textures[id].sampler);
    }
    if (g_textures[id].sampler_nearest != NULL)
    {
        SDL_ReleaseGPUSampler(g_device, g_textures[id].sampler_nearest);
    }
    if (g_textures[id].texture != NULL)
    {
        SDL_ReleaseGPUTexture(g_device, g_textures[id].texture);
    }
    memset(&g_textures[id], 0, sizeof(g_textures[id]));
}

void MikuPan_GPUUploadTextureRGBA8(unsigned int id, int width, int height,
                                   const void* pixels, int pitch)
{
    GPUTextureEntry* entry = TextureEntry(id);
    if (entry == NULL || pixels == NULL || width <= 0 || height <= 0)
    {
        return;
    }

    if (pitch <= 0)
    {
        pitch = width * 4;
    }

    MikuPan_GPUFlushRenderPass();

    unsigned int upload_size = (unsigned int) (pitch * height);
    SDL_GPUTransferBuffer* transfer = AcquireUploadTransfer(upload_size);
    if (transfer == NULL)
    {
        info_log("Texture upload of %u bytes failed: %s", upload_size,
                 SDL_GetError());
        return;
    }

    void* mapped = SDL_MapGPUTransferBuffer(g_device, transfer, true);
    if (mapped == NULL)
    {
        info_log("Mapping a %u byte texture upload failed: %s", upload_size,
                 SDL_GetError());
        return;
    }
    memcpy(mapped, pixels, upload_size);
    SDL_UnmapGPUTransferBuffer(g_device, transfer);

    SDL_GPUTextureTransferInfo src = {};
    src.transfer_buffer = transfer;
    src.offset = 0;
    src.pixels_per_row = (Uint32) (pitch / 4);
    src.rows_per_layer = (Uint32) height;

    SDL_GPUTextureRegion dst = {};
    dst.texture = entry->texture;
    dst.w = (Uint32) width;
    dst.h = (Uint32) height;
    dst.d = 1;

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(g_cmd);
    SDL_UploadToGPUTexture(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);
}

int MikuPan_GPUReadTextureRGBA8(unsigned int texture_id, int width, int height,
                                unsigned char* out_rgba)
{
    GPUTextureEntry* entry = TextureEntry(texture_id);
    if (entry == NULL || out_rgba == NULL || width <= 0 || height <= 0)
    {
        return 0;
    }

    if (texture_id == g_scene_texture_id)
    {
        MikuPan_GPUResolveSceneForSampling();
    }
    MikuPan_GPUFlushRenderPass();
    const unsigned int pitch = (unsigned int) width * 4u;
    const unsigned int size = pitch * (unsigned int) height;
    SDL_GPUTransferBuffer* transfer = AcquireReadbackTransfer(size);
    if (transfer == NULL)
    {
        return 0;
    }

    SDL_GPUTextureRegion src = {};
    src.texture = entry->texture;
    src.w = (Uint32) width;
    src.h = (Uint32) height;
    src.d = 1;
    SDL_GPUTextureTransferInfo dst = {};
    dst.transfer_buffer = transfer;
    dst.pixels_per_row = (Uint32) width;
    dst.rows_per_layer = (Uint32) height;

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(g_cmd);
    SDL_DownloadFromGPUTexture(copy, &src, &dst);
    SDL_EndGPUCopyPass(copy);

    FlushStreamData();
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(g_cmd);
    g_cmd = SDL_AcquireGPUCommandBuffer(g_device);
    SDL_WaitForGPUFences(g_device, true, &fence, 1);
    SDL_ReleaseGPUFence(g_device, fence);

    void* mapped = SDL_MapGPUTransferBuffer(g_device, transfer, false);
    if (mapped != NULL)
    {
        memcpy(out_rgba, mapped, size);
        SDL_UnmapGPUTransferBuffer(g_device, transfer);
    }
    DoneWithReadbackTransfer();
    return mapped != NULL;
}

int MikuPan_GPUBlitTextureRegion(unsigned int src_texture_id, int src_x,
                                 int src_y, int src_w, int src_h,
                                 unsigned int dst_texture_id, int dst_w,
                                 int dst_h)
{
    GPUTextureEntry* src = TextureEntry(src_texture_id);
    GPUTextureEntry* dst = TextureEntry(dst_texture_id);
    if (src == NULL || dst == NULL || g_cmd == NULL || src_w <= 0
        || src_h <= 0 || dst_w <= 0 || dst_h <= 0)
    {
        return 0;
    }

    if (src_x < 0 || src_y < 0 || src_x + src_w > src->width
        || src_y + src_h > src->height || dst_w > dst->width
        || dst_h > dst->height)
    {
        return 0;
    }

    if (src_texture_id == g_scene_texture_id)
    {
        MikuPan_GPUResolveSceneForSampling();
    }
    MikuPan_GPUFlushRenderPass();

    SDL_GPUBlitInfo blit = {};
    blit.source.texture = src->texture;
    blit.source.x = (Uint32) src_x;
    blit.source.y = (Uint32) src_y;
    blit.source.w = (Uint32) src_w;
    blit.source.h = (Uint32) src_h;
    blit.destination.texture = dst->texture;
    blit.destination.w = (Uint32) dst_w;
    blit.destination.h = (Uint32) dst_h;
    blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
    blit.filter = SDL_GPU_FILTER_NEAREST;
    blit.cycle = false;
    SDL_BlitGPUTexture(g_cmd, &blit);
    return 1;
}

static int MikuPan_GPUReadTextureRGBA8Region(unsigned int texture_id, int x,
                                             int y, int width, int height,
                                             unsigned char* out_rgba)
{
    GPUTextureEntry* entry = TextureEntry(texture_id);
    if (entry == NULL || out_rgba == NULL || width <= 0 || height <= 0)
    {
        return 0;
    }

    if (x < 0 || y < 0 || x + width > entry->width
        || y + height > entry->height)
    {
        return 0;
    }

    if (texture_id == g_scene_texture_id)
    {
        MikuPan_GPUResolveSceneForSampling();
    }
    MikuPan_GPUFlushRenderPass();

    const unsigned int pitch = (unsigned int)width * 4u;
    const unsigned int size = pitch * (unsigned int)height;
    SDL_GPUTransferBuffer* transfer = AcquireReadbackTransfer(size);
    if (transfer == NULL)
    {
        return 0;
    }

    SDL_GPUTextureRegion src = {};
    src.texture = entry->texture;
    src.x = (Uint32)x;
    src.y = (Uint32)y;
    src.w = (Uint32)width;
    src.h = (Uint32)height;
    src.d = 1;
    SDL_GPUTextureTransferInfo dst = {};
    dst.transfer_buffer = transfer;
    dst.pixels_per_row = (Uint32)width;
    dst.rows_per_layer = (Uint32)height;

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(g_cmd);
    SDL_DownloadFromGPUTexture(copy, &src, &dst);
    SDL_EndGPUCopyPass(copy);

    FlushStreamData();
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(g_cmd);
    g_cmd = SDL_AcquireGPUCommandBuffer(g_device);
    SDL_WaitForGPUFences(g_device, true, &fence, 1);
    SDL_ReleaseGPUFence(g_device, fence);

    void* mapped = SDL_MapGPUTransferBuffer(g_device, transfer, false);
    if (mapped != NULL)
    {
        memcpy(out_rgba, mapped, size);
        SDL_UnmapGPUTransferBuffer(g_device, transfer);
    }
    DoneWithReadbackTransfer();
    return mapped != NULL;
}

int MikuPan_GPUReadTextureR8(unsigned int texture_id, int size,
                             unsigned char* out_r8)
{
    GPUTextureEntry* entry = TextureEntry(texture_id);
    if (entry == NULL || out_r8 == NULL || size <= 0)
    {
        return 0;
    }

    const unsigned int byte_count = (unsigned int) size * (unsigned int) size;
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    info.size = byte_count;
    SDL_GPUTransferBuffer* transfer =
        SDL_CreateGPUTransferBuffer(g_device, &info);
    if (transfer == NULL)
    {
        return 0;
    }

    SDL_GPUTextureRegion src = {};
    src.texture = entry->texture;
    src.w = (Uint32) size;
    src.h = (Uint32) size;
    src.d = 1;
    SDL_GPUTextureTransferInfo dst = {};
    dst.transfer_buffer = transfer;
    dst.pixels_per_row = (Uint32) size;
    dst.rows_per_layer = (Uint32) size;

    /* Use a dedicated command buffer for the readback rather than the frame's
     * g_cmd. The swapchain is acquired lazily and bound to g_cmd (see
     * MikuPan_GPUSetTarget); submitting and swapping g_cmd here would leave
     * MikuPan_GPUEndFrame presenting a desynced swapchain and crash. A separate
     * buffer reads the texture's last-submitted contents (the previous frame's
     * shadow map), which is fine for a debug probe and leaves the frame intact. */
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(g_device);
    if (cmd == NULL)
    {
        SDL_ReleaseGPUTransferBuffer(g_device, transfer);
        return 0;
    }

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_DownloadFromGPUTexture(copy, &src, &dst);
    SDL_EndGPUCopyPass(copy);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (fence != NULL)
    {
        SDL_WaitForGPUFences(g_device, true, &fence, 1);
        SDL_ReleaseGPUFence(g_device, fence);
    }

    void* mapped = SDL_MapGPUTransferBuffer(g_device, transfer, false);
    if (mapped != NULL)
    {
        memcpy(out_r8, mapped, byte_count);
        SDL_UnmapGPUTransferBuffer(g_device, transfer);
    }
    SDL_ReleaseGPUTransferBuffer(g_device, transfer);
    return mapped != NULL;
}

static void RestoreDepthQueryGpuState(const GPURenderState *state,
                                      unsigned int vao, int shader)
{
    if (state != NULL)
    {
        g_state = *state;
    }

    g_bound_vao = vao;
    g_current_shader = shader;
    g_last_bound_pipeline = NULL;
    MikuPan_ResetRenderStateCache();
}

static int MikuPan_GPUDepthQueryProjectWorldToTarget(const float world_pos[4],
                                                     float *screen_x,
                                                     float *screen_y)
{
    if (world_pos == NULL
        || screen_x == NULL
        || screen_y == NULL
        || g_depth_query_width <= 0
        || g_depth_query_height <= 0)
    {
        return -1;
    }

    float view_pos[4];
    float clip_pos[4];
    const float *view = (const float *)WorldView;
    const float *proj = (const float *)projection;

    for (int row = 0; row < 4; row++)
    {
        view_pos[row] = 
            view[row] * world_pos[0] +
            view[4 + row] * world_pos[1] +
            view[8 + row] * world_pos[2] +
            view[12 + row] * world_pos[3];
    }

    for (int row = 0; row < 4; row++)
    {
        clip_pos[row] = proj[row] * view_pos[0] +
            proj[4 + row] * view_pos[1] +
            proj[8 + row] * view_pos[2] +
            proj[12 + row] * view_pos[3];
    }

    if (clip_pos[3] <= 0.00001f)
    {
        return 0;
    }

    const float ndc_x = clip_pos[0] / clip_pos[3];
    const float ndc_y = clip_pos[1] / clip_pos[3];
    const float margin_x =
        MIKUPAN_DEPTH_QUERY_SCREEN_MARGIN / (float)g_depth_query_width * 2.0f;
    const float margin_y =
        MIKUPAN_DEPTH_QUERY_SCREEN_MARGIN / (float)g_depth_query_height * 2.0f;

    if (ndc_x < -1.0f - margin_x
        || ndc_x > 1.0f + margin_x
        || ndc_y < -1.0f - margin_y
        || ndc_y > 1.0f + margin_y)
    {
        return 0;
    }

    *screen_x = (ndc_x * 0.5f + 0.5f) * (float)g_depth_query_width;
    *screen_y = (1.0f - (ndc_y * 0.5f + 0.5f)) * (float)g_depth_query_height;
    return 1;
}

static int DepthQueryQueuedIndex(const MikuPanDepthQueryKey *key)
{
    for (int i = 0; i < g_depth_query_request_count; i++)
    {
        if (g_depth_query_requests[i].active
            && DepthQueryKeysEqual(&g_depth_query_requests[i].key, key))
        {
            return i;
        }
    }

    return -1;
}

static int AddDepthQueryDownload(MikuPanDepthQueryPendingBatch *batch,
                                 const MikuPanDepthQueryKey *key,
                                 float screen_x, float screen_y,
                                 unsigned int marker_id)
{
    GPUTextureEntry *entry = TextureEntry(g_depth_query_texture_id);
    if (batch == NULL
        || key == NULL
        || entry == NULL
        || g_depth_query_width <= 0
        || g_depth_query_height <= 0)
    {
        return 0;
    }

    if (batch->count >= MIKUPAN_DEPTH_QUERY_MAX_REQUESTS)
    {
        return 0;
    }

    if (screen_x < -MIKUPAN_DEPTH_QUERY_SCREEN_MARGIN
        || screen_x > (float) g_depth_query_width + MIKUPAN_DEPTH_QUERY_SCREEN_MARGIN
        || screen_y < -MIKUPAN_DEPTH_QUERY_SCREEN_MARGIN
        || screen_y > (float) g_depth_query_height
                          + MIKUPAN_DEPTH_QUERY_SCREEN_MARGIN)
    {
        SetDepthQueryCache(key, 0, g_gpu_frame);
        return 0;
    }

    const int cx =
        MikuPan_ClampInt((int)(screen_x + 0.5f), 0,g_depth_query_width - 1);
    const int cy =
        MikuPan_ClampInt((int)(screen_y + 0.5f), 0,g_depth_query_height - 1);
    const int ry = MikuPan_ClampInt(MIKUPAN_DEPTH_QUERY_SCREEN_RADIUS,
                                    MIKUPAN_DEPTH_QUERY_MIN_READ_RADIUS,
                                    MIKUPAN_DEPTH_QUERY_MAX_READ_RADIUS);
    /* Fixed 64-pixel rows (see MIKUPAN_DEPTH_QUERY_READ_WIDTH), slid inside
     * the target at the edges so the marker column is always included. */
    const int read_width = MikuPan_ClampInt(MIKUPAN_DEPTH_QUERY_READ_WIDTH, 1,
                                            g_depth_query_width);
    const int x0 = MikuPan_ClampInt(cx - read_width / 2, 0,
                                    g_depth_query_width - read_width);
    const int y0 = MikuPan_ClampInt(cy - ry, 0, g_depth_query_height - 1);
    const int x1 = x0 + read_width;
    const int y1 = MikuPan_ClampInt(cy + ry + 1, 1, g_depth_query_height);
    const int width = x1 - x0;
    const int height = y1 - y0;

    if (width <= 0 || height <= 0)
    {
        SetDepthQueryCache(key, 0, g_gpu_frame);
        return 0;
    }

    const unsigned int byte_count = (unsigned int)width * (unsigned int)height * 4u;
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    info.size = byte_count;
    SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(g_device, &info);
    if (transfer == NULL)
    {
        return 0;
    }

    SDL_GPUTextureRegion src {};
    src.texture = entry->texture;
    src.x = (Uint32)x0;
    src.y = (Uint32)y0;
    src.w = (Uint32)width;
    src.h = (Uint32)height;
    src.d = 1;

    SDL_GPUTextureTransferInfo dst {};
    dst.transfer_buffer = transfer;
    dst.pixels_per_row = (Uint32)width;
    dst.rows_per_layer = (Uint32)height;

    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(g_cmd);
    if (copy == NULL)
    {
        SDL_ReleaseGPUTransferBuffer(g_device, transfer);
        return 0;
    }

    SDL_DownloadFromGPUTexture(copy, &src, &dst);
    SDL_EndGPUCopyPass(copy);

    MikuPanDepthQueryPendingEntry *pending = &batch->entries[batch->count++];
    pending->active = 1;
    pending->key = *key;
    pending->transfer = transfer;
    pending->byte_count = byte_count;
    pending->marker_id = marker_id;
    return 1;
}

static int DepthQuerySelectGroup(int count, const float *x, const float *y,
                                 const int *rendered, const int *representative,
                                 int *group)
{
    int group_count = 0;
    for (int i = 0; i < count; i++)
    {
        if (rendered[i] || representative[i] != i) continue;
        int overlaps = 0;
        for (int j = 0; j < group_count; j++)
        {
            const int other = group[j];
            if (fabsf(x[i] - x[other]) < 2.0f && fabsf(y[i] - y[other]) < 2.0f)
            {
                overlaps = 1;
                break;
            }
        }
        if (!overlaps) group[group_count++] = i;
    }
    return group_count;
}

static void FlushDepthQueryQueuedRequests(void)
{
    if (g_depth_query_request_count <= 0 || g_cmd == NULL)
    {
        g_depth_query_request_count = 0;
        return;
    }

    if (!EnsureDepthQueryTargets())
    {
        DepthQueryReportFailure("target allocation failed");
        g_depth_query_request_count = 0;
        return;
    }

    MikuPanDepthQueryPendingBatch *batch = AllocDepthQueryPendingBatch();
    if (batch == NULL)
    {
        DepthQueryReportFailure("pending batch limit reached");
        g_depth_query_request_count = 0;
        return;
    }

    batch->submitted_frame = g_gpu_frame;

    GPURenderState saved_state = g_state;
    unsigned int saved_vao = g_bound_vao;
    int saved_shader = g_current_shader;

    MikuPan_SetCurrentShaderProgram(BOUNDING_BOX_SHADER);
    MikuPan_PipelineInfo *pipeline = MikuPan_GetPipelineInfo(POSITION4);
    if (pipeline == NULL)
    {
        ReleaseDepthQueryPendingBatch(batch);
        RestoreDepthQueryGpuState(&saved_state, saved_vao, saved_shader);
        g_depth_query_request_count = 0;
        return;
    }

    float positions[MIKUPAN_DEPTH_QUERY_MAX_REQUESTS][4];
    float marker_x[MIKUPAN_DEPTH_QUERY_MAX_REQUESTS];
    float marker_y[MIKUPAN_DEPTH_QUERY_MAX_REQUESTS];
    MikuPanDepthQueryKey keys[MIKUPAN_DEPTH_QUERY_MAX_REQUESTS];
    int draw_count = 0;

    for (int i = 0; i < g_depth_query_request_count; i++)
    {
        MikuPanDepthQueryRequest *request = &g_depth_query_requests[i];
        if (!request->active)
        {
            continue;
        }

        float query_pos[4] = {
            request->world_pos[0],
            request->world_pos[1],
            request->world_pos[2],
            1.0f,
        };
        float mx = request->screen_x;
        float my = request->screen_y;
        const int projected = MikuPan_GPUDepthQueryProjectWorldToTarget(
            query_pos, &mx, &my);

        if (projected == 0)
        {
            SetDepthQueryCache(&request->key, 0, g_gpu_frame);
            continue;
        }

        if (projected < 0)
        {
            const float sx = (float)g_depth_query_width /
                             (float)MIKUPAN_DEPTH_QUERY_REFERENCE_WIDTH;
            const float sy = (float)g_depth_query_height /
                             (float)MIKUPAN_DEPTH_QUERY_REFERENCE_HEIGHT;
            mx = request->screen_x * sx;
            my = request->screen_y * sy;
        }

        memcpy(positions[draw_count], query_pos, sizeof(query_pos));
        marker_x[draw_count] = mx;
        marker_y[draw_count] = my;
        keys[draw_count] = request->key;
        draw_count++;
    }

    /* Self-check marker, given in clip space and drawn with identity
     * view/projection: the pixel centre nearest the screen centre, at clip
     * z -0.999 (depth 0.0005 after MikuPanFixClipZ), which no rendered
     * surface can be in front of. */
    int canary_index = -1;
    if (draw_count > 0 && draw_count < MIKUPAN_DEPTH_QUERY_MAX_REQUESTS)
    {
        const float cx = (float)(g_depth_query_width / 2) + 0.5f;
        const float cy = (float)(g_depth_query_height / 2) + 0.5f;
        canary_index = draw_count;
        positions[draw_count][0] = cx / (float)g_depth_query_width * 2.0f - 1.0f;
        positions[draw_count][1] = 1.0f - cy / (float)g_depth_query_height * 2.0f;
        positions[draw_count][2] = -0.999f;
        positions[draw_count][3] = 1.0f;
        marker_x[draw_count] = cx;
        marker_y[draw_count] = cy;
        keys[draw_count].kind = MIKUPAN_DEPTH_QUERY_CANARY_KIND;
        keys[draw_count].object_id = 0;
        keys[draw_count].point_index = 0;
        draw_count++;
    }

    g_depth_query_request_count = 0;

    if (draw_count <= 0)
    {
        ReleaseDepthQueryPendingBatch(batch);
        RestoreDepthQueryGpuState(&saved_state, saved_vao, saved_shader);
        return;
    }

    MikuPan_GPUBindVertexArray(pipeline->vao);
    MikuPan_GPUUploadBuffer(pipeline->buffers[0].id,
                            (unsigned int)(sizeof(float) * 4 * draw_count),
                            positions);

    float identity[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    memcpy(g_uniforms.model, identity, sizeof(g_uniforms.model));
    // IDs distinguish nearby markers. Overlapping raster footprints need separate passes.
    int rendered[MIKUPAN_DEPTH_QUERY_MAX_REQUESTS] = {};
    int representative[MIKUPAN_DEPTH_QUERY_MAX_REQUESTS];
    int remaining = 0;
    for (int i = 0; i < draw_count; i++)
    {
        representative[i] = i;
        for (int j = 0; j < i && i != canary_index; j++)
        {
            if (memcmp(positions[i], positions[j], sizeof(positions[i])) == 0)
            {
                representative[i] = representative[j];
                break;
            }
        }
        if (representative[i] == i) remaining++;
    }
    while (remaining > 0)
    {
        int group[MIKUPAN_DEPTH_QUERY_MAX_REQUESTS];
        const int group_count = DepthQuerySelectGroup(
            draw_count, marker_x, marker_y, rendered, representative, group);

        BeginDepthQueryPass();
        if (g_pass == NULL)
        {
            DepthQueryReportFailure("render pass failed");
            break;
        }
        MikuPan_GPUSetRenderState3D();
        MikuPan_GPUSetDepthWrite(0);
        MikuPan_GPUSetBlendMode(0, MIKUPAN_GPU_BLEND_NORMAL);
        MikuPan_GPUSetCullNone();

        for (int j = 0; j < group_count; j++)
        {
            const int i = group[j];
            const float query_color[4] = {
                (float)(i & 3) / 3.0f,
                (float)((i >> 2) & 3) / 3.0f,
                (float)((i >> 4) & 3) / 3.0f, 1.0f,
            };
            memcpy(g_uniforms.uColor, query_color, sizeof(query_color));
            memcpy(g_uniforms.view,
                   i == canary_index ? identity : (float *)WorldView,
                   sizeof(g_uniforms.view));
            memcpy(g_uniforms.projection,
                   i == canary_index ? identity : (float *)projection,
                   sizeof(g_uniforms.projection));
            g_vertex_uniform_dirty = 1;
            g_fragment_uniform_dirty = 1;
            MikuPan_GPUDrawArrays(GL_POINTS, i, 1);
            rendered[i] = 1;
            remaining--;
        }
        MikuPan_GPUFlushRenderPass();
        for (int j = 0; j < group_count; j++)
        {
            const int marker = group[j];
            for (int i = 0; i < draw_count; i++)
            {
                if (representative[i] == marker)
                {
                    if (!AddDepthQueryDownload(batch, &keys[i], marker_x[i], marker_y[i],
                                               (unsigned int)marker))
                    {
                        DepthQueryReportFailure("readback scheduling failed");
                    }
                }
            }
        }
    }

    // Leave the scene camera in the uniform block, as before the self-check.
    memcpy(g_uniforms.view, (float *)WorldView, sizeof(g_uniforms.view));
    memcpy(g_uniforms.projection, (float *)projection,
           sizeof(g_uniforms.projection));

    RestoreSceneTargetAfterDepthQuery();
    RestoreDepthQueryGpuState(&saved_state, saved_vao, saved_shader);

    if (batch->count <= 0)
    {
        ReleaseDepthQueryPendingBatch(batch);
        return;
    }

    g_depth_query_submitting_batch = batch;
}

int MikuPan_GPUDepthQueryPointVisibleWorldScreenQueued(int kind,
                                                       int object_id,
                                                       int point_index,
                                                       const float world_pos[4],
                                                       float screen_x,
                                                       float screen_y)
{
    if (world_pos == NULL || g_device == NULL || g_cmd == NULL)
    {
        return -1;
    }

    MikuPanDepthQueryKey key;
    key.kind = kind;
    key.object_id = object_id;
    key.point_index = point_index;

    const int visible = GetDepthQueryCacheResult(&key);
    const int existing = DepthQueryQueuedIndex(&key);
    MikuPanDepthQueryRequest *request = NULL;

    if (existing >= 0)
    {
        request = &g_depth_query_requests[existing];
    }
    else if (g_depth_query_request_count < MIKUPAN_DEPTH_QUERY_MAX_REQUESTS)
    {
        request = &g_depth_query_requests[g_depth_query_request_count++];
        memset(request, 0, sizeof(*request));
        request->active = 1;
        request->key = key;
    }

    if (request != NULL)
    {
        request->world_pos[0] = world_pos[0];
        request->world_pos[1] = world_pos[1];
        request->world_pos[2] = world_pos[2];
        request->world_pos[3] = 1.0f;
        request->screen_x = screen_x;
        request->screen_y = screen_y;
    }

    else
    {
        DepthQueryReportFailure("request limit reached");
    }

    if (g_depth_query_fallback)
    {
        /* This driver keeps losing the self-check marker, so GPU results
         * read as hidden. Answer "visible when on screen" (the PS2 test
         * without its occlusion) rather than hiding every ghost and hint;
         * requests keep being queued so the self-check can recover. */
        float query_pos[4] = {world_pos[0], world_pos[1], world_pos[2], 1.0f};
        float sx = screen_x;
        float sy = screen_y;
        return MikuPan_GPUDepthQueryProjectWorldToTarget(query_pos, &sx, &sy)
               != 0;
    }

    return visible;
}

static int MikuPan_GPUDepthQueryReadMarkerRegion(float screen_x,
                                                 float screen_y)
{
    if (g_depth_query_texture_id == 0 || g_depth_query_width <= 0 ||
        g_depth_query_height <= 0 || g_depth_query_readback == NULL)
    {
        return -1;
    }

    if (screen_x < -MIKUPAN_DEPTH_QUERY_SCREEN_MARGIN ||
        screen_x > (float)g_depth_query_width +
                       MIKUPAN_DEPTH_QUERY_SCREEN_MARGIN ||
        screen_y < -MIKUPAN_DEPTH_QUERY_SCREEN_MARGIN ||
        screen_y > (float)g_depth_query_height +
                       MIKUPAN_DEPTH_QUERY_SCREEN_MARGIN)
    {
        return -1;
    }

    const int cx = MikuPan_ClampInt((int)(screen_x + 0.5f), 0,
                                    g_depth_query_width - 1);
    const int cy = MikuPan_ClampInt((int)(screen_y + 0.5f), 0,
                                    g_depth_query_height - 1);
    const int rx = MikuPan_ClampInt(
        MIKUPAN_DEPTH_QUERY_SCREEN_RADIUS,
                                    MIKUPAN_DEPTH_QUERY_MIN_READ_RADIUS,
                                    MIKUPAN_DEPTH_QUERY_MAX_READ_RADIUS);
    const int ry = MikuPan_ClampInt(
        MIKUPAN_DEPTH_QUERY_SCREEN_RADIUS,
                                    MIKUPAN_DEPTH_QUERY_MIN_READ_RADIUS,
                                    MIKUPAN_DEPTH_QUERY_MAX_READ_RADIUS);

    const int x0 = MikuPan_ClampInt(cx - rx, 0, g_depth_query_width - 1);
    const int y0 = MikuPan_ClampInt(cy - ry, 0, g_depth_query_height - 1);
    const int x1 = MikuPan_ClampInt(cx + rx + 1, 1, g_depth_query_width);
    const int y1 = MikuPan_ClampInt(cy + ry + 1, 1, g_depth_query_height);
    const int width = x1 - x0;
    const int height = y1 - y0;

    if (width <= 0 || height <= 0)
    {
        return -1;
    }

    if (!MikuPan_GPUReadTextureRGBA8Region(g_depth_query_texture_id, x0, y0,
                                           width, height,
                                           g_depth_query_readback))
    {
        return -1;
    }

    const unsigned int count = (unsigned int)width * (unsigned int)height;
    for (unsigned int i = 0; i < count; i++)
    {
        const unsigned char *p = &g_depth_query_readback[i * 4u];
        if (p[0] != 0 || p[1] != 0 || p[2] != 0 || p[3] != 0)
        {
            return 1;
        }
    }

    return 0;
}

int MikuPan_GPUDepthQueryPointVisibleWorldScreen(const float world_pos[4],
                                                 float screen_x,
                                                 float screen_y)
{
    if (world_pos == NULL || g_cmd == NULL)
    {
        return -1;
    }

    if (!EnsureDepthQueryTargets())
    {
        return -1;
    }

    GPURenderState saved_state = g_state;
    unsigned int saved_vao = g_bound_vao;
    int saved_shader = g_current_shader;

    MikuPan_SetCurrentShaderProgram(BOUNDING_BOX_SHADER);
    MikuPan_PipelineInfo *pipeline = MikuPan_GetPipelineInfo(POSITION4);
    if (pipeline == NULL)
    {
        RestoreDepthQueryGpuState(&saved_state, saved_vao, saved_shader);
        return -1;
    }

    /* CheckPointDepth() treats PP_JUDGE.p as an XYZ translation. Several
     * original callers leave p[3] as 0.0 or uninitialized because the PS2 path
     * ignores it when building the local translation matrix. The native GPU
     * query consumes the value as homogeneous W, so force point semantics here
     * instead of requiring original gameplay callsites to sanitize p[3]. */
    const float query_pos[4] = {
        world_pos[0], world_pos[1], world_pos[2], 1.0f,
    };

    float marker_x = screen_x;
    float marker_y = screen_y;
    const int projected =
        MikuPan_GPUDepthQueryProjectWorldToTarget(query_pos, &marker_x,
                                                  &marker_y);
    if (projected == 0)
    {
        RestoreDepthQueryGpuState(&saved_state, saved_vao, saved_shader);
        return 0;
    }

    if (projected < 0)
    {
        const float sx = (float)g_depth_query_width /
                         (float)MIKUPAN_DEPTH_QUERY_REFERENCE_WIDTH;
        const float sy = (float)g_depth_query_height /
                         (float)MIKUPAN_DEPTH_QUERY_REFERENCE_HEIGHT;
        marker_x = screen_x * sx;
        marker_y = screen_y * sy;
    }

    MikuPan_GPUBindVertexArray(pipeline->vao);
    MikuPan_GPUUploadBuffer(pipeline->buffers[0].id, sizeof(float[4]),
                            query_pos);

    BeginDepthQueryPass();
    if (g_pass == NULL)
    {
        RestoreSceneTargetAfterDepthQuery();
        RestoreDepthQueryGpuState(&saved_state, saved_vao, saved_shader);
        return -1;
    }

    /* Draw a marker against the rendered scene depth. Invisible movement blockers
     * do not participate unless they were rendered into the depth buffer. */
    float identity[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    memcpy(g_uniforms.model, identity, sizeof(g_uniforms.model));
    memcpy(g_uniforms.view, (float *)WorldView, sizeof(g_uniforms.view));
    memcpy(g_uniforms.projection, (float *)projection,
           sizeof(g_uniforms.projection));
    float query_color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    memcpy(g_uniforms.uColor, query_color, sizeof(g_uniforms.uColor));
    g_vertex_uniform_dirty = 1;
    g_fragment_uniform_dirty = 1;

    MikuPan_GPUSetRenderState3D();
    MikuPan_GPUSetDepthWrite(0);
    MikuPan_GPUSetBlendMode(0, MIKUPAN_GPU_BLEND_NORMAL);
    MikuPan_GPUSetCullNone();

    MikuPan_GPUDrawArrays(GL_POINTS, 0, 1);
    MikuPan_GPUFlushRenderPass();

    int visible = MikuPan_GPUDepthQueryReadMarkerRegion(marker_x, marker_y);
    if (visible < 0)
    {
        int ok = MikuPan_GPUReadTextureRGBA8(
            g_depth_query_texture_id, g_depth_query_width, g_depth_query_height,
            g_depth_query_readback);

        visible = 0;
        if (ok)
        {
            const unsigned int count =
                (unsigned int)g_depth_query_width * (unsigned int)g_depth_query_height;
            for (unsigned int i = 0; i < count; i++)
            {
                const unsigned char *p = &g_depth_query_readback[i * 4u];
                if (p[0] != 0 || p[1] != 0 || p[2] != 0 || p[3] != 0)
                {
                    visible = 1;
                    break;
                }
            }
        }
        else
        {
            visible = -1;
        }
    }

    RestoreSceneTargetAfterDepthQuery();
    RestoreDepthQueryGpuState(&saved_state, saved_vao, saved_shader);
    return visible;
}

int MikuPan_GPUDepthQueryPointVisibleWorld(const float world_pos[4])
{
    return MikuPan_GPUDepthQueryPointVisibleWorldScreen(
        world_pos, 320.0f, 112.0f);
}

int MikuPan_GPUCopyTexture(unsigned int src_texture_id,
                           unsigned int dst_texture_id, int width, int height)
{
    GPUTextureEntry* src = TextureEntry(src_texture_id);
    GPUTextureEntry* dst = TextureEntry(dst_texture_id);
    if (src == NULL || dst == NULL || width <= 0 || height <= 0)
    {
        return 0;
    }

    if (src_texture_id == g_scene_texture_id)
    {
        MikuPan_GPUResolveSceneForSampling();
    }
    MikuPan_GPUFlushRenderPass();

    SDL_GPUTextureLocation src_loc = {};
    src_loc.texture = src->texture;
    SDL_GPUTextureLocation dst_loc = {};
    dst_loc.texture = dst->texture;

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(g_cmd);
    if (copy == NULL)
    {
        return 0;
    }
    SDL_CopyGPUTextureToTexture(copy, &src_loc, &dst_loc, (Uint32) width,
                                (Uint32) height, 1, true);
    SDL_EndGPUCopyPass(copy);
    return 1;
}

unsigned int MikuPan_GPURegisterVertexArray(int pipeline_type,
                                            unsigned int num_buffers,
                                            const unsigned int* buffers,
                                            unsigned int ibo)
{
    unsigned int id = AllocVaoId();
    if (id == 0)
    {
        return 0;
    }
    MikuPan_GPUUpdateVertexArrayBuffers(id, num_buffers, buffers, ibo);
    g_vaos[id].pipeline_type = pipeline_type + 1;
    return id;
}

void MikuPan_GPUUpdateVertexArrayBuffers(unsigned int vao,
                                         unsigned int num_buffers,
                                         const unsigned int* buffers,
                                         unsigned int ibo)
{
    if (vao == 0 || vao >= MIKUPAN_GPU_MAX_VAOS)
    {
        return;
    }
    if (num_buffers > 4)
    {
        num_buffers = 4;
    }
    g_vaos[vao].num_buffers = num_buffers;
    memset(g_vaos[vao].buffers, 0, sizeof(g_vaos[vao].buffers));
    for (unsigned int i = 0; i < num_buffers; i++)
    {
        g_vaos[vao].buffers[i] = buffers ? buffers[i] : 0;
    }
    g_vaos[vao].ibo = ibo;
}

void MikuPan_GPUBindVertexArray(unsigned int vao)
{
    g_bound_vao = vao;
}

void MikuPan_GPUReleaseVertexArray(unsigned int vao)
{
    if (vao == 0 || vao >= MIKUPAN_GPU_MAX_VAOS)
    {
        return;
    }
    /* pipeline_type == 0 marks the slot free for AllocVaoId to reclaim. */
    memset(&g_vaos[vao], 0, sizeof(g_vaos[vao]));
    if (vao < g_next_vao_id)
    {
        g_next_vao_id = vao;
    }
    if (g_bound_vao == vao)
    {
        g_bound_vao = 0;
    }
}

unsigned int MikuPan_GPUGetBoundVertexArray(void)
{
    return g_bound_vao;
}

void MikuPan_GPUSetCurrentShader(int shader_index)
{
    g_current_shader = shader_index;
}

int MikuPan_GPUGetCurrentShader(void)
{
    return g_current_shader;
}

void MikuPan_GPUInvalidatePipelines(void)
{
    for (int i = 0; i < MIKUPAN_GPU_MAX_PIPELINES; i++)
    {
        if (g_pipeline_cache[i].pipeline != NULL)
        {
            SDL_ReleaseGPUGraphicsPipeline(g_device,
                                           g_pipeline_cache[i].pipeline);
        }
        memset(&g_pipeline_cache[i], 0, sizeof(g_pipeline_cache[i]));
    }
    g_last_bound_pipeline = NULL;
}

static SDL_GPUGraphicsPipeline* GetPipeline(unsigned int primitive)
{
    if (g_current_shader < 0 || g_bound_vao == 0
        || g_bound_vao >= MIKUPAN_GPU_MAX_VAOS)
    {
        return NULL;
    }

    /* Key on the vertex-format type (shared by all VAOs of that type), not the
     * VAO instance — otherwise every mesh-cache entry spawns its own pipeline. */
    int pipeline_type = g_vaos[g_bound_vao].pipeline_type - 1;

    unsigned int state_hash = RenderStateHash();
    for (int i = 0; i < MIKUPAN_GPU_MAX_PIPELINES; i++)
    {
        GPUPipelineEntry* entry = &g_pipeline_cache[i];
        if (entry->used && entry->shader_index == g_current_shader
            && entry->pipeline_type == pipeline_type
            && entry->primitive == primitive && entry->state_hash == state_hash
            && entry->color_format == g_target_color_format
            && entry->depth_format == g_target_depth_format
            && entry->sample_count == g_target_sample_count)
        {
            return entry->pipeline;
        }
    }

    MikuPan_PipelineInfo* pipeline_info =
        MikuPan_GetPipelineInfo((enum MikuPan_PipelineType) pipeline_type);
    if (pipeline_info == NULL)
    {
        return NULL;
    }

    SDL_GPUVertexBufferDescription vb_desc[4] = {};
    SDL_GPUVertexAttribute attrs[16] = {};
    unsigned int attr_count = 0;
    for (unsigned int i = 0; i < pipeline_info->num_buffers && i < 4; i++)
    {
        MikuPan_BufferObjectInfo* bo = &pipeline_info->buffers[i];
        vb_desc[i].slot = i;
        vb_desc[i].pitch =
            bo->num_attributes > 0 ? (Uint32) bo->attributes[0].stride : 0;
        vb_desc[i].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        for (unsigned int j = 0; j < bo->num_attributes && attr_count < 16; j++)
        {
            MikuPan_AttributeInfo* ai = &bo->attributes[j];
            attrs[attr_count].location = ai->index;
            attrs[attr_count].buffer_slot = i;
            attrs[attr_count].format = VertexFormatFromSize(ai->size);
            attrs[attr_count].offset = ai->offset;
            attr_count++;
        }
    }

    SDL_GPUColorTargetBlendState blend{};
    blend.enable_blend = g_state.blend ? true : false;
    switch (g_state.blend_mode)
    {
        case MIKUPAN_GPU_BLEND_FIXED_ALPHA:
            blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;
            blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR;
            blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
            break;
        case MIKUPAN_GPU_BLEND_ADDITIVE:
            blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
            break;

        case MIKUPAN_GPU_BLEND_SUBTRACTIVE:
            /* Cd - Cs * As */
            blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            blend.color_blend_op = SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
            break;

        case MIKUPAN_GPU_BLEND_SRC_MINUS_DST_ALPHA:
            /* Cs * As - Cd * As = (Cs - Cd) * As */
            blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            blend.color_blend_op = SDL_GPU_BLENDOP_SUBTRACT;
            break;

        case MIKUPAN_GPU_BLEND_SRC_TIMES_DST_ADD:
            /* The shader writes As into RGB, so blending adds As * Cd. */
            blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_DST_COLOR;
            blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
            break;

        case MIKUPAN_GPU_BLEND_NORMAL:
        default:
            blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            blend.dst_color_blendfactor =
                SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
            break;
    }
    /* Alpha channel: keep the destination (framebuffer) alpha opaque instead of
     * blending it like a colour. With SRC_ALPHA here, every semi-transparent 2D
     * sprite drives the framebuffer alpha below 1. D3D12 ignores swapchain alpha
     * so desktop looks fine, but Android/Vulkan SurfaceFlinger composites the
     * surface USING that alpha, making all 2D sprites/HUD translucent against
     * whatever is behind the window. ONE + ONE_MINUS_SRC_ALPHA (and ONE + ONE
     * for additive) leaves a cleared-to-1 target at alpha 1 everywhere. ImGui's
     * backend does the same, which is why its overlay stayed correct. RGB
     * (the visible colour) is unaffected on every backend. */
    blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    blend.dst_alpha_blendfactor =
        g_state.blend_mode == MIKUPAN_GPU_BLEND_ADDITIVE ||
                g_state.blend_mode == MIKUPAN_GPU_BLEND_SRC_TIMES_DST_ADD
            ? SDL_GPU_BLENDFACTOR_ONE
            : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    blend.enable_color_write_mask = g_state.color_mask_enabled ? true : false;
    blend.color_write_mask = g_state.color_mask;

    SDL_GPUColorTargetDescription color_desc{};
    color_desc.format = g_target_color_format;
    color_desc.blend_state = blend;

    SDL_GPUGraphicsPipelineCreateInfo info = {};
    info.vertex_shader = MikuPan_GetGPUVertexShader(g_current_shader);
    info.fragment_shader = MikuPan_GetGPUFragmentShader(g_current_shader);
    info.vertex_input_state.vertex_buffer_descriptions = vb_desc;
    info.vertex_input_state.num_vertex_buffers = pipeline_info->num_buffers;
    info.vertex_input_state.vertex_attributes = attrs;
    info.vertex_input_state.num_vertex_attributes = attr_count;
    info.primitive_type = PrimitiveFromGL(primitive);
    info.rasterizer_state.fill_mode = g_state.fill_mode;
    info.rasterizer_state.cull_mode = g_state.cull_mode;
    info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    info.rasterizer_state.enable_depth_clip = true;
    info.rasterizer_state.enable_depth_bias = g_state.depth_bias ? true : false;
    info.rasterizer_state.depth_bias_constant_factor = -1.0f;
    info.rasterizer_state.depth_bias_slope_factor = -1.0f;
    info.multisample_state.sample_count =
        SampleCountFromMSAA(g_target_sample_count);
    info.depth_stencil_state.enable_depth_test =
        g_state.depth_test ? true : false;
    info.depth_stencil_state.enable_depth_write =
        g_state.depth_write ? true : false;
    info.depth_stencil_state.compare_op = g_state.compare;
    info.target_info.color_target_descriptions = &color_desc;
    info.target_info.num_color_targets = 1;
    info.target_info.has_depth_stencil_target =
        g_target_has_depth ? true : false;
    info.target_info.depth_stencil_format = g_target_depth_format;

    SDL_GPUGraphicsPipeline* pipeline =
        SDL_CreateGPUGraphicsPipeline(g_device, &info);
    if (pipeline == NULL)
    {
        info_log(
            "SDL_CreateGPUGraphicsPipeline failed: shader=%d vao=%u err=%s",
            g_current_shader, g_bound_vao, SDL_GetError());
        return NULL;
    }

    for (int i = 0; i < MIKUPAN_GPU_MAX_PIPELINES; i++)
    {
        if (!g_pipeline_cache[i].used)
        {
            g_pipeline_cache[i].used = 1;
            g_pipeline_cache[i].shader_index = g_current_shader;
            g_pipeline_cache[i].pipeline_type = pipeline_type;
            g_pipeline_cache[i].primitive = primitive;
            g_pipeline_cache[i].state_hash = state_hash;
            g_pipeline_cache[i].color_format = g_target_color_format;
            g_pipeline_cache[i].depth_format = g_target_depth_format;
            g_pipeline_cache[i].sample_count = g_target_sample_count;
            g_pipeline_cache[i].pipeline = pipeline;
            break;
        }
    }
    return pipeline;
}

static void BeginTargetPassIfNeeded(void)
{
    if (g_pass != NULL)
    {
        return;
    }

    if (!g_target_initialized)
    {
        MikuPan_GPUSetTarget(g_target, g_target_clear);
    }

    if (!CurrentTargetDrawable())
    {
        return;
    }

    SDL_GPUColorTargetInfo color = {};
    const int resolving_scene = g_target_resolve != NULL
                                && g_scene_resolve_requested;
    color.texture = g_target_color;
    color.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
    color.load_op = (!resolving_scene && g_target_clear)
                        ? SDL_GPU_LOADOP_CLEAR
                                                         : SDL_GPU_LOADOP_LOAD;
    color.store_op = SDL_GPU_STOREOP_STORE;
    color.cycle = false;

    if (resolving_scene)
    {
        color.store_op = g_scene_resolve_preserve_msaa
                             ? SDL_GPU_STOREOP_RESOLVE_AND_STORE
                             : SDL_GPU_STOREOP_RESOLVE;
        color.resolve_texture = g_target_resolve;
    }

    /* A depth-only clear (mirror reflection prep) must NOT wipe colour. */
    const int clear_depth =
        !resolving_scene && (g_target_clear || g_target_clear_depth);

    SDL_GPUDepthStencilTargetInfo depth = {};
    SDL_GPUDepthStencilTargetInfo* depth_ptr = NULL;
    if (!resolving_scene && g_target_has_depth && g_target_depth != NULL)
    {
        depth.texture = g_target_depth;
        depth.clear_depth = 1.0f;
        depth.load_op =
            clear_depth ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        depth.store_op = SDL_GPU_STOREOP_STORE;
        depth.stencil_load_op =
            clear_depth ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        depth.clear_stencil = 0;
        depth_ptr = &depth;
    }

    g_pass = SDL_BeginGPURenderPass(g_cmd, &color, 1, depth_ptr);
    g_pass_resolves_scene = resolving_scene && g_pass != NULL;

    if (g_pass == NULL)
    {
        info_log("SDL_BeginGPURenderPass failed: %s", SDL_GetError());
        return;
    }

    if (g_pass != NULL && g_target == MIKUPAN_GPU_TARGET_SCENE
        && g_target_resolve != NULL && !resolving_scene)
    {
        g_scene_resolve_dirty = 1;
    }

    g_scene_resolve_requested = 0;
    g_scene_resolve_preserve_msaa = 1;
    g_target_clear = 0;
    g_target_clear_depth = 0;

    /* New pass: pipeline binding is reset by SDL_GPU, and re-pushing the
     * shared uniform blocks here keeps them valid regardless of command-buffer
     * boundaries. */
    g_last_bound_pipeline = NULL;
    g_light_uniform_dirty = 1;
    g_material_uniform_dirty = 1;
    g_vertex_uniform_dirty = 1;
    g_fragment_uniform_dirty = 1;
    g_vertex_binding_valid = 0;
    g_sampler_binding_valid = 0;
    g_index_binding_valid = 0;

    SDL_GPUViewport vp = {(float) g_viewport[0],
                          (float) g_viewport[1],
                          (float) g_viewport[2],
                          (float) g_viewport[3],
                          0.0f,
                          1.0f};

    SDL_SetGPUViewport(g_pass, &vp);

    if (g_scissor_enabled)
    {
        SDL_SetGPUScissor(g_pass, &g_scissor);
    }
}

void MikuPan_GPUBeginRenderPass(void)
{
    BeginTargetPassIfNeeded();
}

static void ResetColorWriteMask(void)
{
    g_state.color_mask = SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G
                         | SDL_GPU_COLORCOMPONENT_B | SDL_GPU_COLORCOMPONENT_A;
    g_state.color_mask_enabled = 0;
}

void MikuPan_GPUSetRenderState3D(void)
{
    g_state.depth_test = 1;
    g_state.depth_write = 1;
    g_state.compare = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    g_state.blend = 1;
    g_state.blend_mode = MIKUPAN_GPU_BLEND_NORMAL;
    g_state.cull_mode = SDL_GPU_CULLMODE_BACK;
    g_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    g_state.depth_bias = 0;
    ResetColorWriteMask();
}

void MikuPan_GPUSetRenderState3DMirror(void)
{
    MikuPan_GPUSetRenderState3D();
    g_state.cull_mode = SDL_GPU_CULLMODE_FRONT;
}

void MikuPan_GPUSetRenderState2D(void)
{
    g_state.depth_test = 0;
    g_state.depth_write = 0;
    g_state.blend = 1;
    g_state.blend_mode = MIKUPAN_GPU_BLEND_NORMAL;
    g_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    g_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    g_state.depth_bias = 0;
    ResetColorWriteMask();
}

void MikuPan_GPUSetRenderState2DDepth(void)
{
    g_state.depth_test = 1;
    g_state.depth_write = 1;
    g_state.compare = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    g_state.blend = 1;
    g_state.blend_mode = MIKUPAN_GPU_BLEND_NORMAL;
    g_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    g_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    g_state.depth_bias = 0;
    ResetColorWriteMask();
}

void MikuPan_GPUSetRenderStateSprite3D(void)
{
    g_state.depth_test = 1;
    g_state.depth_write = 1;
    g_state.compare = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    g_state.blend = 1;
    g_state.blend_mode = MIKUPAN_GPU_BLEND_NORMAL;
    g_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    g_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    g_state.depth_bias = 0;
    ResetColorWriteMask();
}

void MikuPan_GPUSetRenderStateShadow(void)
{
    g_state.depth_test = 0;
    g_state.depth_write = 0;
    g_state.blend = 0;
    g_state.blend_mode = MIKUPAN_GPU_BLEND_NORMAL;
    g_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    g_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    g_state.depth_bias = 0;
    ResetColorWriteMask();
}

void MikuPan_GPUSetRenderStateShadowReceiver(void)
{
    g_state.depth_test = 1;
    g_state.depth_write = 0;
    g_state.compare = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    g_state.blend = 1;
    g_state.blend_mode = MIKUPAN_GPU_BLEND_NORMAL;
    g_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    g_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    g_state.depth_bias = 1;
    ResetColorWriteMask();
}

void MikuPan_GPUSetDepthWrite(int enabled)
{
    g_state.depth_write = enabled ? 1 : 0;
}
void MikuPan_GPUSetDepthFunc(unsigned int gl_func)
{
    g_state.compare = CompareFromGL(gl_func);
}
void MikuPan_GPUSetBlendMode(int enabled, MikuPan_GPUBlendMode mode)
{
    g_state.blend = enabled ? 1 : 0;
    g_state.blend_mode = (MikuPan_GPUBlendMode)((unsigned int)mode & 0xff);
    g_state.blend_constant = ((unsigned int)mode >> 8) / 128.0f;
}
void MikuPan_GPUSetCullBack(void)
{
    g_state.cull_mode = SDL_GPU_CULLMODE_BACK;
}
void MikuPan_GPUSetCullFront(void)
{
    g_state.cull_mode = SDL_GPU_CULLMODE_FRONT;
}
void MikuPan_GPUSetCullNone(void)
{
    g_state.cull_mode = SDL_GPU_CULLMODE_NONE;
}
void MikuPan_GPUSetColorWriteMask(int r, int g, int b, int a)
{
    g_state.color_mask = 0;

    if (r)
    {
        g_state.color_mask |= SDL_GPU_COLORCOMPONENT_R;
    }

    if (g)
    {
        g_state.color_mask |= SDL_GPU_COLORCOMPONENT_G;
    }

    if (b)
    {
        g_state.color_mask |= SDL_GPU_COLORCOMPONENT_B;
    }

    if (a)
    {
        g_state.color_mask |= SDL_GPU_COLORCOMPONENT_A;
    }

    g_state.color_mask_enabled = 1;
}
void MikuPan_GPUSetFillLine(int enabled)
{
    g_state.fill_mode = enabled ? SDL_GPU_FILLMODE_LINE : SDL_GPU_FILLMODE_FILL;
}

void MikuPan_GPUSetViewport(int x, int y, int w, int h)
{
    g_viewport[0] = x;
    g_viewport[1] = y;
    g_viewport[2] = w;
    g_viewport[3] = h;

    if (g_pass != NULL)
    {
        SDL_GPUViewport vp = {(float) x, (float) y, (float) w,
                              (float) h, 0.0f,      1.0f};
        SDL_SetGPUViewport(g_pass, &vp);
    }
}

void MikuPan_GPUSetScissor(int x, int y, int w, int h)
{
    g_scissor = SDL_Rect{x, y, w, h};
    g_scissor_enabled = 1;

    if (g_pass != NULL)
    {
        SDL_SetGPUScissor(g_pass, &g_scissor);
    }
}

void MikuPan_GPUDisableScissor(void)
{
    g_scissor_enabled = 0;

    if (g_pass != NULL)
    {
        SDL_Rect sc = {0, 0, g_target_width, g_target_height};
        SDL_SetGPUScissor(g_pass, &sc);
    }
}

void MikuPan_GPUClearDepth(void)
{
    MikuPan_GPUFlushRenderPass();
    /* Depth/stencil only — leave the colour buffer (and the mirror reflection
     * already rendered into it) intact. */
    g_target_clear_depth = 1;
}

void MikuPan_GPUSetTarget(MikuPan_GPUTarget target, int clear)
{
    // An empty caster still needs to clear the mask before the receiver samples it.
    if (g_target == MIKUPAN_GPU_TARGET_SHADOW && g_target_clear)
    {
        BeginTargetPassIfNeeded();
    }
    MikuPan_GPUFlushRenderPass();
    g_target = target;
    g_target_clear = clear;
    g_target_initialized = 1;
    g_target_has_depth = 0;
    g_target_depth = NULL;
    g_target_depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    g_target_resolve = NULL;
    g_target_sample_count = 1;

    if (target == MIKUPAN_GPU_TARGET_WINDOW)
    {
        Uint32 swapchain_width = 0;
        Uint32 swapchain_height = 0;

        g_target_color = NULL;
        g_target_color_format = g_swapchain_format;
        g_target_width = 0;
        g_target_height = 0;

        if (g_cmd == NULL || g_window == NULL)
        {
            return;
        }

        if (g_swapchain == NULL)
        {
            if (!SDL_WaitAndAcquireGPUSwapchainTexture(g_cmd, g_window,
                                                       &g_swapchain,
                                                       &swapchain_width,
                    &swapchain_height))
            {
                info_log("SDL_WaitAndAcquireGPUSwapchainTexture failed: %s",
                         SDL_GetError());
                return;
            }
        }

        g_target_color = g_swapchain;
        if (swapchain_width > 0 && swapchain_height > 0)
        {
            g_target_width = (int)swapchain_width;
            g_target_height = (int)swapchain_height;
        }
        else if (g_target_color != NULL)
        {
            SDL_GetWindowSizeInPixels(g_window, &g_target_width,
                                      &g_target_height);
        }

        if (g_window_capture_done != NULL && g_window_capture == NULL
            && g_swapchain != NULL && swapchain_width > 0)
        {
            g_window_capture = CreateWindowCapture(g_target_width,
                                                   g_target_height);
        }
        if (g_window_capture != NULL)
        {
            g_target_color = g_window_capture;
        }
    }
    else
    {
        GPUTextureEntry* resolve = TextureEntry(g_scene_texture_id);
        GPUTextureEntry* depth = TextureEntry(g_scene_depth_id);

        if (g_scene_msaa > 1)
        {
            /* Render into the multisampled colour target and resolve into the
             * single-sample scene texture. */
            GPUTextureEntry* msaa = TextureEntry(g_scene_msaa_color_id);
            g_target_color =
                msaa ? msaa->texture : (resolve ? resolve->texture : NULL);
            g_target_resolve = resolve ? resolve->texture : NULL;
        }
        else
        {
            g_target_color = resolve ? resolve->texture : NULL;
        }

        g_target_sample_count = g_scene_msaa;
        g_target_depth = depth ? depth->texture : NULL;
        g_target_color_format =
            resolve ? resolve->format : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        g_target_depth_format = depth ? depth->format : g_depth_format;
        g_target_width = resolve ? resolve->width : 1;
        g_target_height = resolve ? resolve->height : 1;
        g_target_has_depth = 1;
    }
}

void MikuPan_GPUSetShadowTarget(unsigned int texture_id, int size, int clear)
{
    MikuPan_GPUFlushRenderPass();
    GPUTextureEntry* tex = TextureEntry(texture_id);
    g_target = MIKUPAN_GPU_TARGET_SHADOW;
    g_target_color = tex ? tex->texture : NULL;
    g_target_color_format = tex ? tex->format : SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    g_target_width = size;
    g_target_height = size;
    g_target_has_depth = 0;
    g_target_depth = NULL;
    g_target_depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    g_target_resolve = NULL;
    g_target_sample_count = 1;
    g_target_clear = clear;
    g_target_initialized = 1;
}

void MikuPan_GPUSetScreenCopyTarget(unsigned int texture_id, int width,
                                    int height, int clear)
{
    MikuPan_GPUFlushRenderPass();
    GPUTextureEntry* tex = TextureEntry(texture_id);
    g_target = MIKUPAN_GPU_TARGET_SCREEN_COPY;
    g_target_color = tex ? tex->texture : NULL;
    g_target_color_format =
        tex ? tex->format : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    g_target_width = width;
    g_target_height = height;
    g_target_has_depth = 0;
    g_target_depth = NULL;
    g_target_depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    g_target_resolve = NULL;
    g_target_sample_count = 1;
    g_target_clear = clear;
    g_target_initialized = 1;
}

void MikuPan_GPUSetMirrorTarget(unsigned int color_id, unsigned int depth_id,
                                int clear)
{
    MikuPan_GPUFlushRenderPass();
    GPUTextureEntry* color = TextureEntry(color_id);
    GPUTextureEntry* depth = TextureEntry(depth_id);

    g_target = MIKUPAN_GPU_TARGET_MIRROR;
    g_target_color = color ? color->texture : NULL;
    g_target_color_format = color ? color->format : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    g_target_width = color ? color->width : 1;
    g_target_height = color ? color->height : 1;
    g_target_has_depth = depth != NULL && depth->texture != NULL;
    g_target_depth = depth ? depth->texture : NULL;
    g_target_depth_format = depth ? depth->format : g_depth_format;
    g_target_resolve = NULL;
    g_target_sample_count = 1;
    g_target_clear = clear;
    g_target_clear_depth = clear;
    g_target_initialized = 1;
}

void MikuPan_GPUBindTextureSlot(int slot, unsigned int texture_id)
{
    if (slot < 0 || slot > 1)
    {
        return;
    }

    g_bound_textures[slot] = texture_id;
}

unsigned int MikuPan_GPUGetBoundTexture0(void)
{
    return g_bound_textures[0];
}

SDL_GPUTexture* MikuPan_GPUGetTextureHandle(unsigned int id)
{
    GPUTextureEntry* entry = TextureEntry(id);
    return entry ? entry->texture : NULL;
}

void MikuPan_GPUSetSamplerNearestOverride(int enabled)
{
    enabled = enabled != 0;
    if (g_sampler_nearest_override != enabled)
    {
        g_sampler_nearest_override = enabled;
        g_sampler_binding_valid = 0;
    }
}

/// Returns 0 when the draw must be skipped. Drawing anyway would use whatever
/// the previous draw left bound.
static int BindDrawState(unsigned int primitive)
{
    if (g_vertex_storage_missing)
    {
        return 0;
    }

    GPUVaoEntry* vao = &g_vaos[g_bound_vao];
    SDL_GPUBufferBinding bindings[4] = {};
    unsigned int binding_count = 0;

    for (unsigned int i = 0; i < vao->num_buffers && i < 4; i++)
    {
        if (!ResolveBufferBinding(BufferEntry(vao->buffers[i]), &bindings[i]))
        {
            return 0;
        }
        binding_count++;
    }

    BeginTargetPassIfNeeded();
    if (g_pass == NULL)
    {
        return 0;
    }

    SDL_GPUGraphicsPipeline* pipeline = GetPipeline(primitive);
    if (pipeline == NULL)
    {
        return 0;
    }
    if (pipeline != g_last_bound_pipeline)
    {
        SDL_BindGPUGraphicsPipeline(g_pass, pipeline);
        g_last_bound_pipeline = pipeline;
    }

    if (g_state.blend_mode == MIKUPAN_GPU_BLEND_FIXED_ALPHA)
    {
        const float weight = g_state.blend_constant;
        SDL_SetGPUBlendConstants(g_pass, SDL_FColor{weight, weight, weight, weight});
    }

    /* Skinned draws supply a bone-matrix palette in vertex storage slot 0. The
     * render path sets this only for skinned meshes and clears it afterwards,
     * so non-skinned pipelines (which declare zero storage buffers) never have
     * one bound. */
    if (g_vertex_storage_buffer != NULL)
    {
        SDL_BindGPUVertexStorageBuffers(g_pass, 0, &g_vertex_storage_buffer, 1);
    }

    /* Slot 0 holds per-object matrices (vertex) plus colours/flags/fog
     * (fragment). The vertex matrices change every mesh, but the fragment-read
     * fields usually do not, so push each stage only when its data changed. */
    if (g_vertex_uniform_dirty)
    {
        SDL_PushGPUVertexUniformData(g_cmd, 0, &g_uniforms, sizeof(g_uniforms));
        g_vertex_uniform_dirty = 0;
    }

    if (g_fragment_uniform_dirty)
    {
        SDL_PushGPUFragmentUniformData(g_cmd, 0, &g_uniforms,
                                       sizeof(g_uniforms));
        g_fragment_uniform_dirty = 0;
    }

    /* Slots 1 (lights) and 2 (material) persist across draws; only re-push
     * when their contents changed or a new pass re-armed them. */
    if (g_light_uniform_dirty)
    {
        SDL_PushGPUVertexUniformData(g_cmd, 1, &g_light_data,
                                     sizeof(g_light_data));
        SDL_PushGPUFragmentUniformData(g_cmd, 1, &g_light_data,
                                       sizeof(g_light_data));
        g_light_uniform_dirty = 0;
    }

    if (g_material_uniform_dirty)
    {
        SDL_PushGPUVertexUniformData(g_cmd, 2, &g_material_data,
                                     sizeof(g_material_data));
        SDL_PushGPUFragmentUniformData(g_cmd, 2, &g_material_data,
                                       sizeof(g_material_data));
        g_material_uniform_dirty = 0;
    }

    /* Skip the re-bind when the buffer set is identical to the last draw's.
     * Compare handles and offsets (not just the VAO id) so a buffer that grew
     * or was streamed again is correctly re-bound. */
    if (binding_count > 0)
    {
        int changed = !g_vertex_binding_valid
                      || binding_count != g_last_vertex_buffer_count;
        for (unsigned int i = 0; !changed && i < binding_count; i++)
        {
            if (bindings[i].buffer != g_last_vertex_buffers[i].buffer
                || bindings[i].offset != g_last_vertex_buffers[i].offset)
            {
                changed = 1;
            }
        }
        if (changed)
        {
            SDL_BindGPUVertexBuffers(g_pass, 0, bindings, binding_count);
            for (unsigned int i = 0; i < binding_count; i++)
            {
                g_last_vertex_buffers[i] = bindings[i];
            }
            g_last_vertex_buffer_count = binding_count;
            g_vertex_binding_valid = 1;
        }
    }

    // Every fragment shader is created with num_samplers = 2 (uTexture +
    // uAuxTexture), so SDL_GPU requires exactly two fragment samplers bound at
    // every draw. Fill any unbound slot with the 1x1 white fallback so we never
    // trip "Missing fragment sampler binding!".
    SDL_GPUTextureSamplerBinding samplers[2] = {};
    for (int i = 0; i < 2; i++)
    {
        GPUTextureEntry* tex = TextureEntry(g_bound_textures[i]);
        // The previous receiver can leave the current shadow target in slot 1.
        if (tex != NULL && g_target == MIKUPAN_GPU_TARGET_SHADOW &&
            tex->texture == g_target_color)
        {
            tex = NULL;
        }
        SDL_GPUSampler* sampler = NULL;
        if (tex != NULL)
        {
            sampler = g_sampler_nearest_override && tex->sampler_nearest != NULL
                          ? tex->sampler_nearest
                          : tex->sampler;
        }
        if (tex != NULL && tex->texture != NULL && sampler != NULL)
        {
            samplers[i].texture = tex->texture;
            samplers[i].sampler = sampler;
        }
        else
        {
            samplers[i].texture = g_fallback_texture;
            samplers[i].sampler = g_fallback_sampler;
        }
    }

    /* Skip the re-bind when both sampler slots are unchanged from the last draw. */
    {
        int changed = !g_sampler_binding_valid;
        for (int i = 0; !changed && i < 2; i++)
        {
            if (samplers[i].texture != g_last_sampler_textures[i]
                || samplers[i].sampler != g_last_sampler_samplers[i])
            {
                changed = 1;
            }
        }
        if (changed)
        {
            SDL_BindGPUFragmentSamplers(g_pass, 0, samplers, 2);
            for (int i = 0; i < 2; i++)
            {
                g_last_sampler_textures[i] = samplers[i].texture;
                g_last_sampler_samplers[i] = samplers[i].sampler;
            }
            g_sampler_binding_valid = 1;
        }
    }

    return 1;
}

void MikuPan_GPUDrawArrays(unsigned int gl_mode, int first, int count)
{
    if (count <= 0)
    {
        return;
    }

    if (BindDrawState(gl_mode))
    {
        SDL_DrawGPUPrimitives(g_pass, (Uint32) count, 1, (Uint32) first, 0);
    }
}

void MikuPan_GPUDrawElements(unsigned int gl_mode, int count,
                             unsigned int gl_index_type, const void* indices)
{
    (void) indices;

    if (count <= 0 || g_bound_vao == 0)
    {
        return;
    }

    SDL_GPUBufferBinding binding = {};
    if (ResolveBufferBinding(BufferEntry(g_vaos[g_bound_vao].ibo), &binding)
        && BindDrawState(gl_mode))
    {
        SDL_GPUIndexElementSize index_size =
            gl_index_type == GL_UNSIGNED_SHORT ? SDL_GPU_INDEXELEMENTSIZE_16BIT
                                               : SDL_GPU_INDEXELEMENTSIZE_32BIT;
        /* Index binding persists across draws in a pass; skip the re-bind when
         * the same index buffer + element size is already bound. */
        if (!g_index_binding_valid
            || binding.buffer != g_last_index_buffer.buffer
            || binding.offset != g_last_index_buffer.offset
            || index_size != g_last_index_size)
        {
            SDL_BindGPUIndexBuffer(g_pass, &binding, index_size);
            g_last_index_buffer = binding;
            g_last_index_size = index_size;
            g_index_binding_valid = 1;
        }

        SDL_DrawGPUIndexedPrimitives(g_pass, (Uint32) count, 1, 0, 0, 0);
    }
}

MikuPan_GPUUniformBlock* MikuPan_GPUUniforms(void)
{
    return &g_uniforms;
}
MikuPan_LightData* MikuPan_GPULightData(void)
{
    return &g_light_data;
}
MikuPan_MaterialData* MikuPan_GPUMaterialData(void)
{
    return &g_material_data;
}

static void CopyMatrix3Std140(float out[12], const float* mat)
{
    out[0] = mat[0];
    out[1] = mat[1];
    out[2] = mat[2];
    out[3] = 0.0f;
    out[4] = mat[3];
    out[5] = mat[4];
    out[6] = mat[5];
    out[7] = 0.0f;
    out[8] = mat[6];
    out[9] = mat[7];
    out[10] = mat[8];
    out[11] = 0.0f;
}

void MikuPan_GPUSetMatrix4(const char* name, const float* mat)
{
    if (strcmp(name, "model") == 0)
    {
        memcpy(g_uniforms.model, mat, sizeof(g_uniforms.model));
    }
    else if (strcmp(name, "view") == 0)
    {
        memcpy(g_uniforms.view, mat, sizeof(g_uniforms.view));
    }
    else if (strcmp(name, "projection") == 0)
    {
        memcpy(g_uniforms.projection, mat, sizeof(g_uniforms.projection));
    }
    else if (strcmp(name, "mvp") == 0)
    {
        memcpy(g_uniforms.mvp, mat, sizeof(g_uniforms.mvp));
    }
    else if (strcmp(name, "modelView") == 0)
    {
        memcpy(g_uniforms.modelView, mat, sizeof(g_uniforms.modelView));
    }
    else if (strcmp(name, "viewProj") == 0)
    {
        memcpy(g_uniforms.viewProj, mat, sizeof(g_uniforms.viewProj));
    }
    else if (strcmp(name, "uShadowMatrix") == 0)
    {
        memcpy(g_uniforms.uShadowMatrix, mat, sizeof(g_uniforms.uShadowMatrix));
        g_fragment_uniform_dirty = 1;
    }
    else if (strcmp(name, "uWorldClipView") == 0)
    {
        memcpy(g_uniforms.uWorldClipView, mat,
               sizeof(g_uniforms.uWorldClipView));
    }

    /* All matrices feed the vertex stage; uShadowMatrix additionally feeds the
     * lighting fragment shader (handled above). */
    g_vertex_uniform_dirty = 1;
}

void MikuPan_GPUSetMatrix3(const char* name, const float* mat)
{
    if (strcmp(name, "normalMatrix") == 0)
    {
        CopyMatrix3Std140(g_uniforms.normalMatrix, mat);
    }
    else if (strcmp(name, "viewNormalMatrix") == 0)
    {
        CopyMatrix3Std140(g_uniforms.viewNormalMatrix, mat);
    }

    g_vertex_uniform_dirty = 1;
}

void MikuPan_GPUSetVec4(const char* name, const float* vec)
{
    if (strcmp(name, "uColor") == 0)
    {
        memcpy(g_uniforms.uColor, vec, sizeof(g_uniforms.uColor));
    }
    else if (strcmp(name, "uFog") == 0)
    {
        memcpy(g_uniforms.uFog, vec, sizeof(g_uniforms.uFog));
    }
    else if (strcmp(name, "uFogColor") == 0)
    {
        memcpy(g_uniforms.uFogColor, vec, sizeof(g_uniforms.uFogColor));
    }
    else if (strcmp(name, "uPhotoNegativeContentRect") == 0)
    {
        memcpy(g_uniforms.uPhotoNegativeContentRect, vec,
               sizeof(g_uniforms.uPhotoNegativeContentRect));
    }
    else if (strcmp(name, "uPhotoNegativeRect") == 0)
    {
        memcpy(g_uniforms.uPhotoNegativeRect, vec,
               sizeof(g_uniforms.uPhotoNegativeRect));
    }
    else if (strcmp(name, "uScreenNegative") == 0)
    {
        memcpy(g_uniforms.uScreenNegative, vec,
               sizeof(g_uniforms.uScreenNegative));
    }

    g_vertex_uniform_dirty = 1;
    g_fragment_uniform_dirty = 1;
}

void MikuPan_GPUSetInt(const char* name, int value)
{
    if (strcmp(name, "renderNormals") == 0)
    {
        g_uniforms.uFlags0[0] = value;
    }
    else if (strcmp(name, "disableLighting") == 0)
    {
        g_uniforms.uFlags0[1] = value;
    }
    else if (strcmp(name, "staticLighting") == 0)
    {
        g_uniforms.uFlags0[2] = value;
    }
    else if (strcmp(name, "uMeshLightingMode") == 0)
    {
        g_uniforms.uFlags0[3] = value;
    }
    else if (strcmp(name, "uMirrorSurfacePass") == 0)
    {
        g_uniforms.uFlags1[0] = value;
    }
    else if (strcmp(name, "uShadowEnabled") == 0)
    {
        g_uniforms.uFlags1[1] = value;
    }
    else if (strcmp(name, "uShadowDebugView") == 0)
    {
        g_uniforms.uFlags1[2] = value;
    }
    else if (strcmp(name, "uCrtEnabled") == 0)
    {
        g_uniforms.uFlags1[3] = value;
    }
    else if (strcmp(name, "uBlackWhiteMode") == 0)
    {
        g_uniforms.uFlags2[0] = value;
    }
    else if (strcmp(name, "uPhotoNegativeEnabled") == 0)
    {
        g_uniforms.uFlags2[1] = value;
    }
    else if (strcmp(name, "uPhotoNegativeSourceEnabled") == 0)
    {
        g_uniforms.uFlags2[2] = value;
    }
    else if (strcmp(name, "uUseScreenPos") == 0)
    {
        g_uniforms.uFlags2[3] = value;
    }
    else if (strcmp(name, "uPs2FeedbackEnabled") == 0)
    {
        g_uniforms.uPadFlags[0] = value;
    }
    else if (strcmp(name, "uPs2FeedbackPreviousEnabled") == 0)
    {
        g_uniforms.uPadFlags[1] = value;
    }
    else if (strcmp(name, "uDitherSoftMode") == 0)
    {
        g_uniforms.uPadFlags[2] = value;
    }
    else if (strcmp(name, "uHdrEnabled") == 0)
    {
        g_uniforms.uPadFlags[3] = value;
    }

    (void) name;
    g_vertex_uniform_dirty = 1;
    g_fragment_uniform_dirty = 1;
}

void MikuPan_GPUSetBlackWhiteTexel(int enabled)
{
    enabled = enabled != 0;

    if (g_uniforms.uFlags3[0] != enabled)
    {
        g_uniforms.uFlags3[0] = enabled;
        g_fragment_uniform_dirty = 1;
    }
}

void MikuPan_GPUSetUiHdrOutput(int enabled)
{
    enabled = enabled != 0;

    if (g_uniforms.uFlags3[1] != enabled)
    {
        g_uniforms.uFlags3[1] = enabled;
        g_fragment_uniform_dirty = 1;
    }
}

void MikuPan_GPUSetFloat(const char* name, float value)
{
    if (strcmp(name, "uNormalLength") == 0)
    {
        g_uniforms.uParams0[0] = value;
    }
    else if (strcmp(name, "uShadowStrength") == 0)
    {
        g_uniforms.uParams0[1] = value;
    }
    else if (strcmp(name, "uBrightness") == 0)
    {
        g_uniforms.uParams0[2] = value;
    }
    else if (strcmp(name, "uGamma") == 0)
    {
        g_uniforms.uParams0[3] = value;
    }
    else if (strcmp(name, "uContrast") == 0)
    {
        g_uniforms.uParams1[2] = value;
    }
    else if (strcmp(name, "uShadowDepth") == 0)
    {
        g_uniforms.uParams1[3] = value;
    }
    else if (strcmp(name, "uCrtStrength") == 0)
    {
        g_uniforms.uCrt0[0] = value;
    }
    else if (strcmp(name, "uCrtCurvature") == 0)
    {
        g_uniforms.uCrt0[1] = value;
    }
    else if (strcmp(name, "uCrtOverscan") == 0)
    {
        g_uniforms.uCrt0[2] = value;
    }
    else if (strcmp(name, "uCrtScanlineStrength") == 0)
    {
        g_uniforms.uCrt0[3] = value;
    }
    else if (strcmp(name, "uCrtScanlineScale") == 0)
    {
        g_uniforms.uCrt1[0] = value;
    }
    else if (strcmp(name, "uCrtScanlineThickness") == 0)
    {
        g_uniforms.uCrt1[1] = value;
    }
    else if (strcmp(name, "uCrtMaskStrength") == 0)
    {
        g_uniforms.uCrt1[2] = value;
    }
    else if (strcmp(name, "uCrtMaskScale") == 0)
    {
        g_uniforms.uCrt1[3] = value;
    }
    else if (strcmp(name, "uCrtVignetteStrength") == 0)
    {
        g_uniforms.uCrt2[0] = value;
    }
    else if (strcmp(name, "uCrtVignetteSize") == 0)
    {
        g_uniforms.uCrt2[1] = value;
    }
    else if (strcmp(name, "uCrtChromaOffset") == 0)
    {
        g_uniforms.uCrt2[2] = value;
    }
    else if (strcmp(name, "uCrtBlendStrength") == 0)
    {
        g_uniforms.uCrt2[3] = value;
    }
    else if (strcmp(name, "uCrtBlendRadius") == 0)
    {
        g_uniforms.uCrt3[0] = value;
    }
    else if (strcmp(name, "uCrtNoiseStrength") == 0)
    {
        g_uniforms.uCrt3[1] = value;
    }
    else if (strcmp(name, "uCrtFlickerStrength") == 0)
    {
        g_uniforms.uCrt3[2] = value;
    }
    else if (strcmp(name, "uCrtGlowStrength") == 0)
    {
        g_uniforms.uCrt3[3] = value;
    }
    else if (strcmp(name, "uTime") == 0)
    {
        g_uniforms.uParams1[0] = value;
    }
    else if (strcmp(name, "uScreenNegativeGain") == 0)
    {
        g_uniforms.uScreenNegativeGain[0] = value;
    }
    else if (strcmp(name, "uPhotoNegativeStrength") == 0)
    {
        g_uniforms.uParams1[1] = value;
    }
    else if (strcmp(name, "uPs2FeedbackStrength") == 0)
    {
        g_uniforms.uPs2Feedback[0] = value;
    }
    else if (strcmp(name, "uPs2FeedbackBurn") == 0)
    {
        g_uniforms.uPs2Feedback[1] = value;
    }
    else if (strcmp(name, "uPs2FeedbackSaturation") == 0)
    {
        g_uniforms.uPs2Feedback[2] = value;
    }
    else if (strcmp(name, "uPs2FeedbackGhost") == 0)
    {
        g_uniforms.uPs2Feedback[3] = value;
    }
    else if (strcmp(name, "uHdrPaperWhite") == 0)
    {
        g_uniforms.uHdrOutput[0] = value;
    }
    else if (strcmp(name, "uHdrHeadroom") == 0)
    {
        g_uniforms.uHdrOutput[1] = value;
    }

    g_vertex_uniform_dirty = 1;
    g_fragment_uniform_dirty = 1;
}

void MikuPan_GPUSetVec2(const char* name, float x, float y)
{
    if (strcmp(name, "uTextureSize") == 0)
    {
        g_uniforms.uTextureSize[0] = x;
        g_uniforms.uTextureSize[1] = y;
    }
    else if (strcmp(name, "uOutputSize") == 0)
    {
        g_uniforms.uOutputSize[0] = x;
        g_uniforms.uOutputSize[1] = y;
    }
    else if (strcmp(name, "uShadowSize") == 0)
    {
        g_uniforms.uShadowSize[0] = x;
        g_uniforms.uShadowSize[1] = y;
    }
    else if (strcmp(name, "uFramebufferUvOffset") == 0)
    {
        g_uniforms.uFramebufferUvOffset[0] = x;
        g_uniforms.uFramebufferUvOffset[1] = y;
    }
    else if (strcmp(name, "uFramebufferUvScale") == 0)
    {
        g_uniforms.uFramebufferUvScale[0] = x;
        g_uniforms.uFramebufferUvScale[1] = y;
    }
    else if (strcmp(name, "uFramebufferContentUvMax") == 0)
    {
        g_uniforms.uFramebufferContentUvMax[0] = x;
        g_uniforms.uFramebufferContentUvMax[1] = y;
    }
    else if (strcmp(name, "uRenderSize") == 0)
    {
        g_uniforms.uRenderSize[0] = x;
        g_uniforms.uRenderSize[1] = y;
    }

    g_vertex_uniform_dirty = 1;
    g_fragment_uniform_dirty = 1;
}

MIKUPAN_NAMESPACE_END
