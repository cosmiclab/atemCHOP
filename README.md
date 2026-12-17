# AtemCHOP
TouchDesigner plugin for controlling Blackmagic Design Atem switchers.
This code uses the official BlackMagicDesign Switcher SDK, which should be more stable with new releases of BMD switcher firmware.

Requirements:

- Windows 10 (probably works on 11)
- SDK files you need for building are included in the atemSDK folder but you can update them to the latest version at https://www.blackmagicdesign.com/developer/product/atem

Usage:

- Copy Release/AtemCHOP.dll into a folder called Plugins in the same directory as your TOE.
- Select it from the Custom Operators menu.
- Set IP address.

Some features are still in developmemt and only building for Windows is supported. The following features have been implemented:

- Set IP address of the Atem switcher you want to connect to with the General>Atem IP parameter.
- Set program input for a Mixer Effect(ME) by setting ME#>Program# where # is the number of the ME. (There are pages for four MEs, though how many are useable depends on your switcher) .
- Set preview input for an ME by setting ME#>Preview# where # is the number of the ME. 
- Fade between program and preview input with ME#>Fader# (0.0-1.0).
- Cut from program input to preview input (and swap them) with ME#>Cut#.
- Auto-fade from program input to preview input (and swap them) with ME#>Auto#.
- Cut and auto (with adjustable rate in frames) for up to two DownstreamKeys on the DSK page.
- Report the live state of the switcher as CHOP channels. One set of channels per ME the switcher reports:
  - `prgi#` - program input id
  - `prvi#` - preview input id
  - `fadr#` - raw transition progress (0.0-1.0), resets to 0 when a transition completes
  - `intr#` - 1 while a transition is running, 0 at rest. The falling edge is a completed transition
  - `tbar#` - absolute T-bar handle position (0.0-1.0). Mirror this to a UI fader
  - `fdir#` - 0 if the next transition runs the T-bar up, 1 if it runs it down
  - plus `dsks#` per DownstreamKey (0 or 1 for on air)
- State is driven by SDK callbacks, so changes made from a hardware panel, ATEM Software Control or any other client on the network show up in the output too, not just changes made from this CHOP.
- Tries to reconnect periodically when disconnected.
- Report failures through an Info DAT. Attach an Info DAT to the node and set its Operator to the CHOP; it gives a two column table:
  - `Product Id`, `Status`, `Connection` (Connected / Connecting / Closed)
  - `Errors`, `Warnings` - how many of each are currently held
  - `Error N` / `Warning N` - one row per logged message, newest first, so row 1 is always the most recent. A message repeated back to back is collapsed and suffixed with `(xN)` rather than filling the log
- Anything the switcher SDK rejects is recorded: failed connections, failed program/preview/fader/DSK commands, and callbacks that could not be registered. Commands are logged as errors; a state read-back that fails is a warning, since it only means a value went stale.
- The most recent error also puts the node into TouchDesigner's error state (and the most recent warning into its warning state), so a broken node is visible without an Info DAT attached. Read them from Python with `op('atem1').errors()` and `.warnings()`.
- The log holds the last 32 messages and is not cleared automatically, so a failure during a show is still readable afterwards. Clear it with General>Clear Errors.

Notes on external control:

- Because the switcher can be driven from elsewhere, the ME parameters are only sent when you actually change them. If you set Program 1 to 5 and then someone cuts on the panel, the CHOP reports the new program and leaves it alone instead of pushing 5 straight back.
- The same applies on connect: the CHOP adopts whatever the switcher is already doing rather than overwriting it with the parameter values.
- One consequence is that re-entering a value a parameter already holds does nothing, since nothing changed. Use Cut/Auto, or nudge the parameter to another value and back, to re-assert it.
- `fadr#` is transition *progress*, not a fader position: it runs 0.0-1.0 and resets to 0 when the transition completes and program/preview swap. Mirroring it into a UI fader makes the fader dive to the bottom on every completed transition.
- Use `tbar#` and the Fader parameter instead, with General>Fader Mirroring on (the default). Those are an absolute T-bar handle position that reverses direction each time a transition completes, exactly like the T-bar on a hardware panel: push to 1 to take a transition, then pull back to 0 to take the next one. Mirroring `tbar#` into a UI fader needs no reset logic. Turn Fader Mirroring off to get raw progress on the parameter instead.
- The switcher has no notion of T-bar direction, so `fdir#` is synthesized here and starts at 0 (handle at the bottom) on every connection.
- The output only refreshes when the CHOP cooks. If you need it to track the switcher continuously, make sure something is pulling from it every frame (or wire it into a Null CHOP with cooking forced).

Notes:

- To use this dll you may need to install visual studio with the c++ development module (TODO: figure out exactly why this fixes the problem later (IE. install vs redistributables or something))
