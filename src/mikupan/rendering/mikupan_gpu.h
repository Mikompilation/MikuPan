#include "mikupan/mikupan_region.h"
#ifndef MIKUPAN_GPU_H
#define MIKUPAN_GPU_H

#include "SDL3/SDL_gpu.h"
#include "SDL3/SDL_video.h"
#include "mikupan/mikupan_basictypes.h"
#include "mikupan/mikupan_types.h"
#include "mikupan_shader.h"


MIKUPAN_NAMESPACE_BEGIN

#ifdef __cplusplus
MIKUPAN_EXTERN_C {
#endif

/// Every shader bytecode format shipped in resources/shaders/ (one
/// subdirectory per format, built by cmake/shadercross.cmake). The device is
/// created with this mask so SDL can pick any backend that consumes one of
/// them; mikupan_shader.c loads the file matching the active device.
#define MIKUPAN_GPU_SHADER_FORMATS                                            \
    (SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL                   \
     | SDL_GPU_SHADERFORMAT_MSL)

typedef enum MikuPan_GPUTarget
{
    MIKUPAN_GPU_TARGET_SCENE = 0,
    MIKUPAN_GPU_TARGET_WINDOW,
    MIKUPAN_GPU_TARGET_SHADOW,
    MIKUPAN_GPU_TARGET_SCREEN_COPY,
    MIKUPAN_GPU_TARGET_MIRROR
} MikuPan_GPUTarget;

typedef enum MikuPan_GPUBufferKind
{
    MIKUPAN_GPU_BUFFER_VERTEX = 0,
    MIKUPAN_GPU_BUFFER_INDEX,
    MIKUPAN_GPU_BUFFER_UNIFORM_CPU,
    /// Read-only graphics storage buffer, bound to the vertex stage. Used by the
    /// GPU mesh-skinning path to hold the per-frame bone-matrix palette.
    MIKUPAN_GPU_BUFFER_STORAGE
} MikuPan_GPUBufferKind;

typedef enum MikuPan_GPUBlendMode
{
    MIKUPAN_GPU_BLEND_NORMAL = 0,
    MIKUPAN_GPU_BLEND_ADDITIVE,
    MIKUPAN_GPU_BLEND_SUBTRACTIVE,
    MIKUPAN_GPU_BLEND_SRC_MINUS_DST_ALPHA,
    MIKUPAN_GPU_BLEND_SRC_TIMES_DST_ADD,
    /* The upper byte carries GS FIX until GPUSetBlendMode decodes it. */
    MIKUPAN_GPU_BLEND_FIXED_ALPHA,
} MikuPan_GPUBlendMode;

typedef enum MikuPan_GSAlphaMode
{
    /* (Cs - Cd) * As + Cd = normal source-over */
    MIKUPAN_GS_ALPHA_NORMAL = 0x44,

    /* (Cd - Cs) * As + Cd = destination contrast / finder dither */
    MIKUPAN_GS_ALPHA_DST_MINUS_SRC = 0x41,

    /* (0 - Cs) * As + Cd = subtractive */
    MIKUPAN_GS_ALPHA_SUBTRACTIVE = 0x42,

    /* (Cs - 0) * As + Cd = additive */
    MIKUPAN_GS_ALPHA_ADDITIVE = 0x48,

    /* (Cd - 0) * As + Cd = destination boost */
    MIKUPAN_GS_ALPHA_DST_BOOST = 0x49,

    /* (Cs - Cd) * As + 0 = contrast subtraction */
    MIKUPAN_GS_ALPHA_SRC_MINUS_DST_ALPHA = 0x84,

} MikuPan_GSAlphaMode;

MikuPan_GPUBlendMode MikuPan_GPUBlendModeFromGSAlpha(u_long gs_alpha);

typedef struct MikuPan_GPUUniformBlock
{
    float model[16];
    float view[16];
    float projection[16];
    float mvp[16];
    float modelView[16];
    float viewProj[16];
    float uShadowMatrix[16];
    float uWorldClipView[16];

    float normalMatrix[12];
    float viewNormalMatrix[12];

    float uColor[4];
    float uFog[4];
    float uFogColor[4];
    float uShadowSize[4];
    float uTextureSize[4];
    float uOutputSize[4];
    float uPhotoNegativeContentRect[4];
    float uPhotoNegativeRect[4];
    float uFramebufferUvOffset[4];
    float uFramebufferUvScale[4];
    float uFramebufferContentUvMax[4];
    float uRenderSize[4];

    float uParams0[4];
    float uCrt0[4];
    float uCrt1[4];
    float uCrt2[4];
    float uCrt3[4];
    float uParams1[4];
    // x=strength, y=burn/darkness, z=saturation, w=previous-frame ghost
    float uPs2Feedback[4];
    // rgb=Himuro EF_NEGA colour, a=fade strength
    float uScreenNegative[4];

    int uFlags0[4];
    int uFlags1[4];
    int uFlags2[4];
    // w=HDR output enabled
    int uPadFlags[4];

    // x=paper white in output colorspace, y=usable HDR headroom
    float uHdrOutput[4];

    // x=gray the sampled model texel (black & white mode, baked textures)
    int uFlags3[4];

    // x=EF_NEGA gain
    float uScreenNegativeGain[4];
} MikuPan_GPUUniformBlock;

/// Create the SDL_GPU device and claim the window. gpu_driver requests an
/// SDL_GPU backend by name ("vulkan", "direct3d12", ...); NULL or "" lets SDL
/// pick. Falls back to automatic selection when the named driver fails.
/// gpu_debug creates the device in debug mode (D3D12 debug layer / Vulkan
/// validation): a huge per-command CPU cost, so it should stay off outside of
/// debugging sessions.
int  MikuPan_GPUInit(SDL_Window *window, int vsync, int hdr_enabled,
                     const char *gpu_driver, int gpu_debug);
void MikuPan_GPUShutdown(void);
void MikuPan_GPUWaitIdle(void);
void MikuPan_GPUSetVsync(int vsync);
void MikuPan_GPUSetSwapchainOptions(int vsync, int hdr_enabled);
int MikuPan_GPUIsHdrSwapchainEnabled(void);
int MikuPan_GPUIsHdrDisplayEnabled(void);
int MikuPan_GPUSupportsHdrOutput(void);
float MikuPan_GPUGetHdrSdrWhiteLevel(void);
float MikuPan_GPUGetHdrHeadroom(void);

SDL_GPUDevice *MikuPan_GPUGetDevice(void);
SDL_GPUCommandBuffer *MikuPan_GPUGetCommandBuffer(void);
SDL_GPURenderPass *MikuPan_GPUGetRenderPass(void);
SDL_GPUTextureFormat MikuPan_GPUGetSwapchainFormat(void);

void MikuPan_GPUBeginFrame(void);
void MikuPan_GPUEndFrame(void);
void MikuPan_GPUFlushRenderPass(void);

/// Receives a finished frame exactly as the window shows it, as top-down RGBA8.
typedef void (*MikuPan_GPUWindowCaptureCallback)(const unsigned char *rgba,
                                                 int width, int height);
/// Capture the next frame drawn to the window. `done` runs once, when that
/// frame ends.
void MikuPan_GPURequestWindowCapture(MikuPan_GPUWindowCaptureCallback done);
void MikuPan_GPUBeginRenderPass(void);
void MikuPan_GPUResolveSceneForSampling(void);
void MikuPan_GPUResolveSceneForPresent(void);

void MikuPan_GPUCreateInternalBuffer(int width, int height, int msaa);
void MikuPan_GPUDestroyInternalBuffer(void);
unsigned int MikuPan_GPUGetSceneTextureId(void);
unsigned int MikuPan_GPUGetSceneWidth(void);
unsigned int MikuPan_GPUGetSceneHeight(void);
int MikuPan_GPUGetSceneMSAA(void);

unsigned int MikuPan_GPUCreateBuffer(unsigned int size,
                                     MikuPan_GPUBufferKind kind);
/// A buffer whose contents are uploaded again for every frame that draws it.
/// Any number of uploads per frame is cheap: each draw reads the upload that
/// preceded it, and none of them interrupts the render pass.
unsigned int MikuPan_GPUCreateStreamBuffer(MikuPan_GPUBufferKind kind);
/// Whether the buffer holds contents a draw can use right now. False for a
/// stream buffer not yet uploaded this frame and after a failed upload.
int MikuPan_GPUIsBufferDrawable(unsigned int id);
unsigned int MikuPan_GPUCreateUniformCPUBuffer(unsigned int size);
void MikuPan_GPUReleaseBuffer(unsigned int id);
unsigned int MikuPan_GPUGetLiveBufferCount(void);
unsigned int MikuPan_GPUGetFreeBufferSlotCount(void);
unsigned int MikuPan_GPUGetMaxBufferCount(void);
void MikuPan_GPUUploadBuffer(unsigned int id, unsigned int size,
                             const void *data);
void MikuPan_GPUUpdateUniformCPUBuffer(unsigned int id, unsigned int size,
                                       const void *data);

unsigned int MikuPan_GPUCreateTextureFromSurface(SDL_Surface* surface);

unsigned int MikuPan_GPUCreateTextureRGBA8(int width, int height,
                                           const void *pixels,
                                           int pitch,
                                           int repeat,
                                           int mipmaps);
unsigned int MikuPan_GPUCreateTextureR8Target(int width, int height);
unsigned int MikuPan_GPUCreateRenderTextureRGBA8(int width, int height);
unsigned int MikuPan_GPUCreateDepthTexture(int width, int height);
void MikuPan_GPUReleaseTexture(unsigned int id);
/// Raw SDL_GPUTexture handle for a texture id, or NULL. Used as an ImGui
/// ImTextureID (the SDL_GPU3 backend expects an SDL_GPUTexture*, not the id).
SDL_GPUTexture *MikuPan_GPUGetTextureHandle(unsigned int id);
void MikuPan_GPUSetSamplerNearestOverride(int enabled);
void MikuPan_GPUUploadTextureRGBA8(unsigned int id, int width, int height,
                                   const void *pixels, int pitch);
int MikuPan_GPUReadTextureRGBA8(unsigned int texture_id, int width, int height,
                                unsigned char *out_rgba);
/// Scale a region of one texture onto the top-left dst_w x dst_h of another
/// (a render texture), nearest filter, every channel copied as is. Recorded
/// into the frame's command buffer. Returns 0 if either texture is unknown or
/// the region does not fit.
int MikuPan_GPUBlitTextureRegion(unsigned int src_texture_id, int src_x,
                                 int src_y, int src_w, int src_h,
                                 unsigned int dst_texture_id, int dst_w,
                                 int dst_h);
int MikuPan_GPUReadTextureR8(unsigned int texture_id, int size,
                             unsigned char *out_r8);

/* Render-depth point visibility test.
 *   1 = visible
 *   0 = occluded or clipped
 *  -1 = unavailable
 */
int MikuPan_GPUDepthQueryPointVisibleWorld(const float world_pos[4]);
int MikuPan_GPUDepthQueryPointVisibleWorldScreen(const float world_pos[4],
                                                 float screen_x,
                                                 float screen_y);
// Pending asynchronous results are distinct from tested occlusion (0).
#define MIKUPAN_GPU_DEPTH_QUERY_PENDING (-2)
int MikuPan_GPUDepthQueryPointVisibleWorldScreenQueued(int kind,
                                                       int object_id,
                                                       int point_index,
                                                       const float world_pos[4],
                                                       float screen_x,
                                                       float screen_y);
int MikuPan_GPUCopyTexture(unsigned int src_texture_id,
                           unsigned int dst_texture_id,
                           int width,
                           int height);

unsigned int MikuPan_GPURegisterVertexArray(int pipeline_type,
                                            unsigned int num_buffers,
                                            const unsigned int *buffers,
                                            unsigned int ibo);
void MikuPan_GPUUpdateVertexArrayBuffers(unsigned int vao,
                                         unsigned int num_buffers,
                                         const unsigned int *buffers,
                                         unsigned int ibo);
void MikuPan_GPUBindVertexArray(unsigned int vao);
unsigned int MikuPan_GPUGetBoundVertexArray(void);
/// Free a VAO id registered with MikuPan_GPURegisterVertexArray so the slot can
/// be reused. Call when a mesh-cache entry that owns the VAO is destroyed.
void MikuPan_GPUReleaseVertexArray(unsigned int vao);

void MikuPan_GPUSetCurrentShader(int shader_index);
int  MikuPan_GPUGetCurrentShader(void);
void MikuPan_GPUInvalidatePipelines(void);

void MikuPan_GPUSetRenderState3D(void);
void MikuPan_GPUSetRenderState3DMirror(void);
void MikuPan_GPUSetRenderState2D(void);
void MikuPan_GPUSetRenderState2DDepth(void);
void MikuPan_GPUSetRenderStateSprite3D(void);
void MikuPan_GPUSetRenderStateShadow(void);
void MikuPan_GPUSetRenderStateShadowReceiver(void);
void MikuPan_GPUSetDepthWrite(int enabled);
void MikuPan_GPUSetDepthFunc(unsigned int gl_func);
void MikuPan_GPUSetBlendMode(int enabled, MikuPan_GPUBlendMode mode);
void MikuPan_GPUSetCullBack(void);
void MikuPan_GPUSetCullFront(void);
void MikuPan_GPUSetCullNone(void);
void MikuPan_GPUSetColorWriteMask(int r, int g, int b, int a);
void MikuPan_GPUSetFillLine(int enabled);

void MikuPan_GPUSetViewport(int x, int y, int w, int h);
void MikuPan_GPUSetScissor(int x, int y, int w, int h);
void MikuPan_GPUDisableScissor(void);
void MikuPan_GPUClearDepth(void);

void MikuPan_GPUSetTarget(MikuPan_GPUTarget target, int clear);
void MikuPan_GPUSetShadowTarget(unsigned int texture_id, int size,
                                int clear);
void MikuPan_GPUSetScreenCopyTarget(unsigned int texture_id, int width,
                                    int height, int clear);
void MikuPan_GPUSetMirrorTarget(unsigned int color_id, unsigned int depth_id,
                                int clear);

void MikuPan_GPUBindTextureSlot(int slot, unsigned int texture_id);
unsigned int MikuPan_GPUGetBoundTexture0(void);

/// Bind a storage buffer (created with MIKUPAN_GPU_BUFFER_STORAGE) to vertex
/// storage slot 0 for the next draw(s) in the active pass. Pass 0 to unbind.
/// Used by the GPU skinning path to supply the bone-matrix palette.
void MikuPan_GPUSetVertexStorageBuffer(unsigned int buffer_id);

void MikuPan_GPUDrawArrays(unsigned int gl_mode, int first, int count);
void MikuPan_GPUDrawElements(unsigned int gl_mode, int count,
                             unsigned int gl_index_type,
                             const void *indices);

MikuPan_GPUUniformBlock *MikuPan_GPUUniforms(void);
MikuPan_LightData *MikuPan_GPULightData(void);
MikuPan_MaterialData *MikuPan_GPUMaterialData(void);
void MikuPan_GPUSetMatrix4(const char *name, const float *mat);
void MikuPan_GPUSetMatrix3(const char *name, const float *mat);
void MikuPan_GPUSetVec4(const char *name, const float *vec);
void MikuPan_GPUSetInt(const char *name, int value);
/// Per-draw flag of the textured mesh shader: gray the sampled texel. Only
/// marks the fragment uniforms dirty when the value changes.
void MikuPan_GPUSetBlackWhiteTexel(int enabled);
/* The sprite shader takes its output from sRGB to the HDR swapchain's linear
 * scale (paper white from the last postprocess pass).  Only for UI drawn
 * straight onto the window after that pass. */
void MikuPan_GPUSetUiHdrOutput(int enabled);
void MikuPan_GPUSetFloat(const char *name, float value);
void MikuPan_GPUSetVec2(const char *name, float x, float y);

#ifdef __cplusplus
}
#endif


MIKUPAN_NAMESPACE_END
#endif // MIKUPAN_GPU_H
