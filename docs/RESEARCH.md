# Research and architecture (28 December 2026)

Labels: **[official]** read on the source's own site, **[community]** other developers' findings, **[measured]** seen in this project, **[unknown]** not established.

## Rokori
- [official] Clients for Windows, Mac, Android, iOS (IPA) and Linux, plus Rokori Studio. "Linux runs the Android app in Cordial." No console version is listed. (rokori.com/download)
- [official] Own accounts, or log in with Discord. Sign-up asks for a birthday. Rokori says it is not connected to Roblox Corporation and that you must never enter a Roblox password. (rokori.com/welcome)
- [unknown] Terms, voice rules, game servers and protocol. The terms and privacy addresses redirect to the login page, so they were not read. Check them in your account before running a modified or third-party client.

## Cordial (upstream)
- Loads the unmodified **Android** x86-64 library `libroblox.so` through a ported Android linker, and answers its system calls with host code. It does not explain the Windows EXE's imports.
- Its docs say the engine uses cURL for HTTP and a separate real-time transport ("RtcIoRna") for games, both untouched by Cordial. Its status page lists voice chat as working, and it supports controllers.
- Useful lesson: a host can run an unmodified engine by answering its imports, and a stub should report failure, never fake success.
- Licence GPL-3.0-or-later: any copied code brings that licence.

## Xbox Developer Mode
- UWP apps run in an AppContainer. Ordinary Win32 EXEs are not an app type there. The GDK route needs Microsoft programme approval, so it is not used.
- [community] Up to about 5 GB of memory for an app set to Game; about 1 GB otherwise. The prototype measures this.
- [community, tested on Series S] Generated x64 code runs after a write-then-execute flip with the `FromApp` functions and the `codeGeneration` capability. Memory cannot be writable and executable together. Plain `VirtualAlloc` for executable memory fails.
- [community] DLLs must ship inside the package. Most GDI, tool-help and hook APIs are missing. No child desktop processes.
- [conflicting] D3D12 for UWP: sources disagree on availability and feature level. The prototype measures this.
- [unknown] Microsoft's own Xbox pages were blocked from this environment, so the limits above are not confirmed at source.

## File analysis [measured]
Inputs: `Rokori-Windows-Payload.zip` (sha256 a3ac7872...) and `RokoriCordialSRCLOLLL.tar.gz` (sha256 e5d44324...).

| File | What it is |
|---|---|
| `RokoriPlayerBeta.exe` (2.6 MB, unsigned) | Rokori's launcher and updater. Handles `rokori://` links, starts the client, and has messages such as "%d/%zu patched" and "the client won't trust %s". Imports `CreateProcessW`, `OpenProcess`, `SuspendThread`, `ReadProcessMemory`, `WriteProcessMemory`: it edits strings in the running client |
| `RobloxPlayerBeta.exe` (142 MB, signature present) | Roblox's Windows client, the real game engine. Its code section is encrypted (entropy 8.0) and has neither read nor execute permission on disk. Contains WebRTC and Opus strings, so voice is in here |
| `RobloxPlayerBeta.dll` (22.5 MB, signature present) | Hyperion (Byfron) anti-tamper. The client's only normal import is this DLL's `run` function |
| `RobloxCrashHandler.exe`, `WebView2Loader.dll` | Crash reporting; web view loader |
| `AppSettings.xml` | Points the client at `http://www.rokori.com` |

Not in the ZIP but named in `rbxPkgManifest.txt`: content, fonts, textures, sounds, shaders, `ssl`, the WebView2 runtime installer. The launcher normally installs these.
The signatures were seen, not cryptographically checked.

**The Cordial fork** is upstream Cordial plus ten patches (`rokori-patches/`): Rokori addresses, download from setup.rokori.com, trust in Rokori's signing key, and packaging fixes. The patch titles and docs describe no engine patching; Cordial's own rules forbid it. Its trust file lists Rokori 2.742.0.1059 in **x86_64** and arm64. The app itself is not in the archive.

## Decision
**Option A (host the Windows client) is rejected.**
- Technical: it needs two desktop processes, one writing into the other's memory. A UWP app cannot do that.
- Permission: running it any other way means unpacking or defeating Hyperion, which the project rules forbid.
- More Windows files would not change this.

| Option | State |
|---|---|
| C. Host Rokori's own Android x86-64 engine in a UWP app, as Cordial does on Linux | **Chosen for running on the console.** Departs from the "not Android by default" wish, because the Windows client cannot run |
| D. Rokori on the Ubuntu PC through Cordial, streamed with Sunshine to Moonlight on Xbox | **Usable soonest.** Standard Sunshine and Moonlight do not carry a microphone, so the mic plugs into the PC |

### What option C needs, hardest first
1. The console running foreign x86-64 code: write-then-execute memory, large reservations, and possibly the FS register, which Linux and Android use for thread data. The fork's `docs/analysis/app-bridge.md` shows the engine's stack check using a normal variable instead, so FS may matter less. Measured by the 0.2.0 probe app; confirm against the app file.
2. A Windows port of the ELF loader and about 650 system functions (Cordial forwards about 500 of them to Linux's own C library, which Windows lacks).
3. Graphics: the engine speaks OpenGL ES or Vulkan. Candidate: ANGLE, which translates OpenGL ES to Direct3D 11.
4. Audio and microphone through AudioGraph/WASAPI, answering the engine's OpenSL ES calls. Voice then stays the engine's own.
5. Login page, controller, storage, suspend and resume.

If the app checks for a genuine device or integrity token, that check will not be faked. Cordial is GPL-3.0-or-later, so reused code carries that licence. The app contains Roblox's proprietary engine: keep it out of this project's source and packages.

## The Android engine [measured]
`Rokori.apk` from setup.rokori.com, sha256 47835faf..., v2 and v3 signatures verified against Rokori's own key.
- `lib/x86_64/libroblox.so`: 120 MB, not encrypted, no Hyperion or Byfron strings, no writable+executable segment, no text relocations.
- 576 imports: 74 OpenGL ES, 17 EGL, 55 threading, about 54 Android platform calls, the rest mostly C library, files and sockets.
- WebRTC is built in, so voice belongs to the engine. The fork's notes record a tester hearing microphone audio in a real game on Linux.
- At least 2,867 reads of the stack guard at fs:0x28 and 7 of fs:0, so the FS register is required (this corrects the earlier guess).
- 3,678 constructors run before anything else.
