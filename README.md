# Rokori-Xbox 0.9.1

An experiment that runs Rokori on an Xbox Series X in **Developer Mode**. It is an Xbox app (UWP) with its own small Android layer, and it runs
Rokori's real Android engine (app version 2.742.1059) inside that. It is not made or supported by Rokori.

Neither Rokori's app nor its engine is in this project or its package. The Xbox app downloads the official app from Rokori the first time you start it.

## What works

"Test machine" means Wine on Ubuntu, with the real engine and Rokori's real servers. "Xbox" means seen on a real Xbox Series X. Version 0.9.1 itself has not been confirmed on an Xbox yet.

| Part | State |
|---|---|
| Starting, menus, drawing | Works on the Xbox |
| Signing in with a password | Rokori's robot test is shown as a QR code; reported working on an Xbox with 0.8.x |
| Quick Sign-in | Cannot work: Rokori's own server answers 404 |
| Staying signed in | Saved encrypted; tested only without a real account |
| Joining and leaving games | Joining is reported working on an Xbox. Leaving went well in 18 test sessions on the test machine, not yet checked on the Xbox |
| Controller | Buttons, sticks and triggers sent as Rokori's own app does; left stick tested on the test machine |
| Game sound, microphone | Work on the test machine; voice chat in a game is untested |
| Smoothness | Shader stutter mostly gone on the test machine; a steady 60 FPS is not proven |

**Known problems:** blurry menu pictures (caused by one of Rokori's live settings), two terrain and grass shaders that do not compile, no controller
setup screen yet (half written), and security pages other than the robot test may not work.

## Install on the Xbox

You need an Xbox in Developer Mode, a computer or phone on the same network, and about 1 GB of free space.

1. Open the Device Portal in a browser: `https://<your-xbox-ip>:11443`.
2. Choose **Add** and pick `RokoriXbox-0.9.1.msix`. It installs over older versions signed with the same key.
3. In Dev Home, open the app's details and set its type to **Game**. Without this it gets too little memory.
4. Start it and choose **Start Rokori**. The first time it downloads 316 MB.

If the Xbox refuses the package because of its signature, uninstall the old version first. That also deletes the download and the saved sign-in.

## Use it

| Menu entry | What it does |
|---|---|
| Start Rokori | Starts Rokori |
| Network probe | Checks the internet connection |
| Sound and microphone test | Plays a soft tone and measures the microphone |
| Graphics test | Draws for 15 seconds |
| Exit | Closes the app |

- **Sign in** with your user name and password, not with Quick Sign-in. If a QR code appears, scan it with your phone and pass Rokori's test there.
- **Leave Rokori:** hold **View + Menu** for two seconds.
- The first minutes of a new game can stutter while its shaders are compiled. They are saved for the next time.

## When something goes wrong

Get the report before you open the app again: Device Portal, **File explorer**, `LocalAppData`, `RokoriXbox.Prototype...`, `LocalState`.

- `report.txt` is the latest start, `report-previous.txt` the one before.
- `pacing:` lines show how even the frames were, `graphics: hardware acceleration` which graphics processor is used, and `FAULT` or `RBXCRASH` where it crashed.
- Passwords, cookies and typed text are never written to the report. Never share `sign-in.bin` or `storage.bin`.

## Build it

On Ubuntu 24.04. Package list and details: `docs/BUILD.md`. The first build downloads about 900 MB of tools and needs about 6 GB of space.

```bash
./build.sh                      # makes build/RokoriXbox.msix
./sign.sh                       # makes build/RokoriXbox-signed.msix
./get_engine.sh                 # gets and checks the engine, for the tests only
android/test.sh                 # tests the Android library under Wine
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
