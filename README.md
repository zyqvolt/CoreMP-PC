# Core Multiplayer for PC

The open-source PC launcher, installer and client integration for Core Multiplayer (CoreMP).

| Part | Folder | State |
|---|---|---|
| Launcher (`coremp.exe`, C++ Win32) | `launcher/` | builds on Linux |
| Splash, startup text, chat and 0.3.DL (`coremp-hook.dll`, C++ Win32) | `hook/` | builds on Linux |
| Installer (NSIS) | `installer/` | builds with staged support files |
| CoreMP client R3 | repo `SAMP-0.3.7-R3`, branch `sa-ol` | in progress |
| CoreMP client R5 | repo `samp-0.3.7-R5`, branch `sa-ol` | planned |

## Support the project

If you find CoreMP useful, please consider giving this repository a star.

If you think my work deserves a coffee, you can [buy me one on Ko-fi](https://ko-fi.com/zyqvolt). Thank you for your support!

## Build on Linux

Install `g++`, `g++-mingw-w64-i686`, `nsis`, `python3`, and Pillow (`python3-pil`). Run these commands from the launcher repository root.

```sh
make -C launcher
make -C launcher test
make -C hook test
makensis installer/sa-ol.nsi
installer/stage-support.sh /path/to/R3-client-checkout /path/to/R5-client-checkout
makensis -DFULL installer/sa-ol.nsi
```

The build puts `coremp.exe`, `coremp-hook.dll`, the x86 `WebView2Loader.dll`, and `WebView2-LICENSE.txt` in `launcher/build/`. There are two installers from the same script:

- `installer/build/CoreMP-Setup.exe` is the public one. It installs the launcher, CoreMP game module, `WebView2Loader.dll`, shortcuts and the uninstaller, and no SA-MP files. This one goes to the public releases.
- `installer/build/CoreMP-Setup-Full.exe` (`-DFULL` or `-DRELEASE`) also carries the R3 and R5 clients and their support files. Private releases only.
 For a portable release, install `zip` and run `make -C launcher release` to produce `launcher/build/coremp.zip`. Extract the whole archive before running `coremp.exe`.
The staging script takes the support files from each client checkout. For a release, put the official 32-bit R3-1 and R5 clients at `installer/payload/R3/samp.dll` and `installer/payload/R5/samp.dll`, then run `makensis -DRELEASE installer/sa-ol.nsi`. A `-DFULL` build without them supplies a text placeholder for either missing DLL and labels the installer as a preview.

## Run on Windows

Use GTA San Andreas 1.0 US or EU (32-bit) with a supported WebView2 runtime. Setup asks for your GTA folder and installs the launcher (and, in the full build, both clients) under `%LOCALAPPDATA%\CoreMP` for the current user. Use the tabs to open Favorites, Internet, or Recent. Open Settings with the gear in the title bar. Search by server name, mode, or language. To add a favorite by IPv4 address and port, select **+** next to search. The launcher saves the nickname and GTA path where the official launcher can read them, and stores CoreMP preferences under `HKCU\Software\CoreMP`.

## Clients

On first start, and from **Settings → Clients**, the launcher shows whether 0.3.7-R3 and 0.3.7-R5 are installed. **Import from my SA-MP install** reads `samp.dll` from the GTA folder, identifies it by SHA-256 (official 0.3.7-R3-1 or 0.3.7-R5; other known versions are reported as not supported) and copies it with `samp.saa`, the `SAMP` folder, `bass.dll`, the fonts and images into `%LOCALAPPDATA%\CoreMP\<R3|R5>`. **Download** reads a client manifest from the URL in **Settings → Advanced** (`{version}` in the URL becomes `R3` or `R5`; the build default comes from `make CLIENT_MANIFEST_URL=https://...` and is empty for now). Every file is checked against its size and SHA-256 before it is used, and an interrupted download resumes from where it stopped. **Play** with a missing client opens this setup.

Servers reporting 0.3.DL receive a **DL** badge. Joining one selects **0.3.DL (CoreMP)**, which uses the official R3-1 files and enables the game's custom model downloads in memory. Choose that client manually for a DL server that does not report a version. DL mode supports R3's object slots 0–999. Both installers and the portable release include the game module.

```json
{
  "version": "0.3.7-R5",
  "files": [
    {"path": "samp.dll", "url": "https://example.org/R5/samp.dll", "sha256": "b72b5dbe725f81864ca3f78bc7063bda56cc05fc7188af822fa7a754432553a2", "size": 1204224},
    {"path": "SAMP/SAMP.img", "url": "https://example.org/R5/SAMP.img", "sha256": "...", "size": 47261696}
  ]
}
```

The manifest lists `samp.dll` and every file in `launcher/support-files.txt`, each exactly once.

## Switching versions

Changing the default or a server's client version copies the chosen DLL and support files into GTA immediately. **Play** opens the join dialog. **Join** checks the files again before starting GTA. **Settings** shows the active DLL version. If Windows blocks writes to the GTA folder, the launcher offers to restart as administrator.

**Settings → Game → CoreMP splash & text** controls the animated loading screen and the CoreMP startup message. It is enabled by default for the SHA-256-verified official 0.3.7-R3-1 and R5 DLLs. Other DLLs keep their own splash and startup message. The module applies the branding in memory.

**Settings → Game → CoreMP chat extras** adds inline emoji, mention highlighting and smooth scrolling for the same two clients. Chat uses SA-MP’s font, font size and page size. The translucent chat background fades in while you type and can be disabled in Settings. Optional timestamps appear in HH:MM pills using the same SA-MP font. Use Page Up, Page Down or the wheel with chat open to scroll. Open chat with T or F6, then click the smiley beside the input or press Tab to open the emoji picker. Scroll for more emoji, then click one or use the arrow keys and Enter to insert its shortcode at the caret. Players on other clients receive the shortcode as plain text. The chat uses Twemoji 15.1.0 graphics by Twitter, Inc. and other contributors under CC BY 4.0. The installer and portable ZIP include the licenses and attribution.

CoreMP saves the first copy of any existing file it needs to replace under `CoreMP\backup`, with the same folder structure. Existing `SAMP/custom.img` and `SAMP/CUSTOM.ide` files are preserved. The uninstaller restores the backups, removes the active CoreMP DLL where there is no backup, and removes the versioned clients, launcher, and shortcuts. Shared support files without backups and user settings are retained.

Servers can advertise banners, logos, Discord invites, and websites. The selected server uses the banner for the active theme when available and falls back to the other banner. The launcher fetches HTTPS images in the background and keeps up to 32 MiB of compressed images in `%LOCALAPPDATA%\CoreMP\cache`.

## Launcher build details

The launcher embeds the HTML, CSS, JavaScript, and header logo. The executable, Setup version information, and Settings → About read the build version from `launcher/VERSION`. On Windows 10 and 11, Microsoft's WebView2 loader looks for the installed Evergreen Runtime. If that lookup fails, CoreMP tries the runtime folders registered in Edge Update for the machine and for the current user, then the Edge Beta, Dev, or Canary channels. Startup failures show the attempted locations and HRESULTs. If the runtime is missing, CoreMP offers to download and run Microsoft's signed Evergreen installer.

For the optional webview/webview host, supply an amalgamated header and build from a clean launcher directory.

```sh
make -C launcher WEBVIEW_INCLUDE=/path/to/amalgamation
```

Windows 7 SP1, Windows 8, and Windows 8.1 use the fixed x86 runtime under `%LOCALAPPDATA%\CoreMP\webview2-109`. To enable automatic provisioning, pass `WEBVIEW109_SHA256` with the verified SHA-256 of the Microsoft 109.0.1518.78 x86 Fixed Version cabinet when building. The download and verification run only on the legacy systems. An existing unpacked fixed runtime can also be used from that directory. [Microsoft Fixed Version cabinet](https://msedge.sf.dl.delivery.mp.microsoft.com/filestreamingservice/files/3ab721fa-3e93-4b4b-982e-ee81a8a0156f/Microsoft.WebView2.FixedVersionRuntime.109.0.1518.78.x86.cab)

The optional headless state test runs with `make -C launcher test-web` and Node.js. Node.js is unnecessary for building or using the launcher.

The approved Core Multiplayer icon and theme-specific wordmarks are in `launcher/resources/`. The wordmark artwork uses Poppins Bold and SemiBold by Indian Type Foundry under the SIL Open Font License 1.1. [Poppins license](https://github.com/google/fonts/blob/main/ofl/poppins/OFL.txt)

## License

Original CoreMP code is available under the [MIT License](LICENSE). Third-party components and assets keep their existing licenses and attribution notices, including WebView2, Twemoji and the wordmark artwork.
