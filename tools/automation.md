# Scripted play

Set `MIKUPAN_AUTOMATION` to the path of a command file before starting the game.
The game then attaches a virtual gamepad and runs the file one line at a time.
When it reaches the end it keeps watching the file, so commands can be appended
while the game runs. It works while the window is in the background.

| Command | Effect |
| --- | --- |
| `wait <frames>` | Do nothing for that many frames |
| `press <button> [frames]` | Hold a button (4 frames by default), then release it |
| `down <button>` / `up <button>` | Hold or release a button until told otherwise |
| `axis <axis> <value>` | Set a stick (`leftx`, `lefty`, `rightx`, `righty`: -1 to 1) or trigger (`lefttrigger`, `righttrigger`: 0 to 1) |
| `shot <name>` | Save the whole window, text and HUD included, as `<name>.png` beside the command file |
| `quit` | Close the game |
| `# text` | Comment |

Buttons are `cross`, `circle`, `square`, `triangle`, `start`, `select`, `l1`,
`r1`, `l3`, `r3`, `up`, `down`, `left` and `right`, or any SDL gamepad button
name. They go through the player's own controller bindings.

Each command is logged with the frame number and the current game and in-game
modes. The script uses the real saves and settings, so back those up first.
