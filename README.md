# Rokori-Xbox 1.0.6

An experiment that runs Rokori on an Xbox Series X in **Developer Mode**. It is an Xbox app (UWP) with its own small Android layer, and it runs
Rokori's real Android engine (app version 2.742.1059) inside that. It is not made or supported by Rokori.

**Optimized for the Xbox Series X and tested on a real one.** Not tested on the Xbox Series S.

| Console | State |
|---|---|
| Xbox Series X | Tested, 1.0.6 included. **Stable 60 FPS** in games once they have loaded |
| Xbox Series S | Unknown / not tested |

What was done for speed: drawing straight on DirectX 12 on a thread of its own, saved shaders, textures in a format the Xbox graphics chip reads directly, even frame pacing at 60 FPS, all processor cores the Xbox gives to a game, and quick memory handling when a game is left.

Neither Rokori's app nor its engine is in this project or its package. The Xbox app downloads the official app from Rokori the first time you start it.

## What works

"Test machine" means Wine on Ubuntu, with the real engine and Rokori's real servers. "Xbox" means seen on a real Xbox Series X, from its report file or by the player. Version 1.0.6 has been run on one; the figures were measured with versions up to 1.0.5.

| Part | State |
|---|---|
| Starting, menus, drawing | Works on the Xbox |
| Signing in with a password | Works on the Xbox. Rokori's robot test is shown as a QR code to pass on a phone |
| Quick Sign-in | Cannot work: Rokori's own server answers 404 |
| Staying signed in | Works on the Xbox (report of 0.9.4) |
| Joining and leaving games | Work on the Xbox. Leaving held the picture for 4 seconds in 1.0.4 and for 0.7 to 1 second in 1.0.5 (2.8 when the next game is started at once) |
| Controller | Works on the Xbox, with a setup screen for stick drift, dead zones and buttons |
| Keyboard and mouse | Signing in with them works on the test machine; not yet tried on the Xbox |
| Game sound, microphone | Work on the test machine; the microphone opens in a game on the Xbox |
| Voice chat | Works on the Xbox, in several games in a row and for 52 minutes in one (reports of 0.9.8 and 1.0.4) |
| Menu after the avatar shop | Fixed in 1.0.6, confirmed on the Xbox by the player. Rokori's own menu scripts keep a processor core busy once the shop or avatar editor has been open, which held the menu at 38 to 46 FPS. The menu now starts again when you come back to Home, about a second. Inside the shop it was about 45 FPS in 1.0.5 |
| Smoothness | Stable 60 FPS on the Xbox Series X, as the player reports for 1.0.6. Measured with 1.0.5 in three games, once loaded: 25 of 27 readings at 59 or 60 FPS, the other two at 56 and 57. It is lower while a game loads, and one very big game averaged 55.5 FPS over 52 minutes in 1.0.4 |

**Known problems:** blurry menu pictures (caused by one of Rokori's live settings); security pages other than the robot test may not work.

## Install on the Xbox

You need an Xbox in Developer Mode, a computer or phone on the same network, and about 1 GB of free space.

1. Open the Device Portal in a browser: `https://<your-xbox-ip>:11443`.
2. Choose **Add** and pick `RokoriXbox-1.0.6.msix`. It installs over older versions signed with the same key.
3. In Dev Home, open the app's details and set its type to **Game**. Without this it gets too little memory.
4. Start it and choose **Start Rokori**. The first time it downloads 316 MB.

If the Xbox refuses the package because of its signature, uninstall the old version first. That also deletes the download and the saved sign-in.

## Use it

| Menu entry | What it does |
|---|---|
| Start Rokori | Starts Rokori |
| Controller setup | Measures stick drift, tests every button, trigger and stick, changes dead zones and buttons. It also comes up once by itself before the first start; hold View for a second to skip it |
| Graphics | Changes between DirectX 12 and the old way (Direct3D 11), from the next start of Rokori. Choosing DirectX 12 again also gives it a new chance after a failure |
| Rokori version | Shows which Rokori is used and changes over to the one before |
| Network probe | Checks the internet connection |
| Sound and microphone test | Plays a soft tone and measures the microphone |
| Graphics test | Draws for 15 seconds |
| Exit | Closes the app |

- **Sign in** with your user name and password, not with Quick Sign-in. If a QR code appears, scan it with your phone and pass Rokori's test there.
- **Frame counter:** hold **View + Menu** for one second. The same again hides it.
- **Leave Rokori:** hold **View + Menu** for three seconds. A running game is left first, so that Rokori saves its settings (graphics quality, volume and so on); that takes about half a second.
- **Closing it from the Xbox menu**, or when the Xbox puts the app to sleep, does the same. So after a sleep you find yourself in Rokori's Home, not in the game.
- **Keyboard and mouse:** plug them in; Rokori shows its own pointer and keyboard hints.
- The first minutes of a new game can stutter while its shaders are compiled. They are saved for the next time.

## Rokori's updates (new in 1.0.0)

Rokori changes its app from time to time. This app now follows by itself:

- **At the start** it asks Rokori's server whether there is a new version. If so you see **Update coming!** Press A to update now, B for later. Without an answer it updates after 15 seconds. B also stops a running download.
- **While you play** it looks every half hour. The same card comes up over the game: **hold A** for a second to update now, press **B** for later. On a keyboard: Enter and Escape. The game itself goes on on Rokori's server, as online games cannot be paused. Without an answer nothing happens until you start Rokori again.
- Updating closes the game, downloads about 300 MB and starts Rokori again. If the Xbox does not reopen the app, open it yourself; the update then starts by itself.
- Only files signed by Rokori are used. The version before is kept. If the new one does not run in two starts, the app goes back by itself and says so in the report. You can also change over yourself in the menu under **Rokori version**.
- The first start on a new graphics layer comes first: until it has drawn 300 frames, no update is offered.

This updates Rokori, not Rokori-Xbox itself. New versions of Rokori-Xbox still have to be installed by hand.

## Drawing straight on Direct3D 12 (since 0.9.9)

Rokori's drawing goes straight to Direct3D 12 instead of through Windows' Direct3D 11 layer. In 1.0.2 this failed on the Xbox and left a black screen. Since 1.0.3 the app goes over to the old way in the same start, and if no picture comes for 20 seconds after trouble with the graphics, it starts again by itself (or closes; then open it again). The report names the step that failed: `direct12: the device was lost at: ...`. After a failure this version keeps to the old way.

It works on the Xbox since 1.0.4.

When the menu's own scripts keep the Xbox busy (seen after a visit to the avatar shop), the menu is unloaded while you play. When you leave such a game, you come back to Home instead of the page you were on.

## When something goes wrong

Get the report before you open the app again: Device Portal, **File explorer**, `LocalAppData`, `RokoriXbox.Prototype...`, `LocalState`.

- `report.txt` is the latest start, `report-previous.txt` the one before.
- `pacing:` lines show how even the frames were, what they waited for and what the long ones were spent on, `drawing:` and `busy:` where the time of a frame goes, `voice:` how far voice chat came, `Cores:` how many processor cores really work for the app, `engine:` what the engine says about voice chat (without addresses and names), `graphics: hardware acceleration` which graphics processor is used, and `FAULT` or `RBXCRASH` where it crashed.
- Passwords, cookies and typed text are never written to the report. Never share `sign-in.bin` or `storage.bin`.

## Build it

On Ubuntu 24.04. Package list and details: `docs/BUILD.md`. The first build downloads about 900 MB of tools and needs about 6 GB of space.

```bash
./build.sh                      # makes build/RokoriXbox.msix
./sign.sh                       # makes build/RokoriXbox-signed.msix
./get_engine.sh                 # gets and checks the engine, for the tests only
android/test.sh                 # tests the Android library under Wine
tests/buffers.sh                # tests the drawing buffers; "ours 40 textures" tests textures
tests/basics.sh                 # tests text and rounding functions, on Linux
EARLY=1 android/test.sh         # the same, with waits that end early as on Windows
```

`sign.sh` makes a new key if there is none. The key is private and not in the archive, so a package from a new machine will not install over an old one.

## What is where

| Folder | Contents |
|---|---|
| `shell/` | The Xbox app: menu, window, controller, sound devices, downloads, saved sign-in |
| `loader/` | Loads Android libraries into Windows |
| `android/` | The Android layer: system calls, graphics, sound, controller, web pages, saved shaders |
| `android/guest/`, `android/java/` | Code that runs on the Android side: the C library's additions, and the stand-in for Rokori's Java |
| `tests/`, `tools/` | Tests and build helpers |
| `docs/` | Build steps and research |
| `third_party/` | Other people's code, see below |

## Rules of this project

- No bypassing of security, sign-in checks, anti-cheat or moderation, and no faked device checks.
- Rokori's app and engine never go into the package or the archive.
- Nothing is called working before it has been tested.

## Licences

The built app contains code from Cordial under **GPL-3.0**, so it is GPL-3.0 as a whole (see `LICENSE`). If you share it, you must share its source too.
Also used: libjnivm, musl and QR Code generator (MIT), ANGLE (BSD), LLVM's libc++ (Apache-2.0 with exception), Roboto (Apache-2.0), stb_truetype (public domain or MIT).
