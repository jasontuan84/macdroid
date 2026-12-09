<div align="center">

<img src="docs/images/icon.png" width="128" height="128" alt="MacDroid icon">

# MacDroid

**Browse the files on your Android phone the way you use Finder, and see and control its screen from your Mac.**

[![macOS](https://img.shields.io/badge/macOS-26%20Tahoe%2B-000000?logo=apple&logoColor=white)](#requirements)
[![Qt](https://img.shields.io/badge/Qt-6.12-41CD52?logo=qt&logoColor=white)](https://www.qt.io)
[![C++](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)](#tech-stack)
[![Version](https://img.shields.io/badge/version-1.4.0-blue)](CHANGELOG.md)
[![Languages](https://img.shields.io/badge/UI-English%20%7C%20Ti%E1%BA%BFng%20Vi%E1%BB%87t-orange)](#localisation)

[Features](#features) · [Install](#install) · [Build from source](#build-from-source) · [Usage](#usage) · [Troubleshooting](#troubleshooting) · [Dependencies](#dependencies)

</div>

---

MacDroid is a native-looking macOS app for Android phones connected over USB. It lives in the menu bar, notices when a phone is plugged in, and offers two windows:

- **Phone Browser**: a Finder-like file browser over **MTP** (Media Transfer Protocol) with the macOS 26 *Liquid Glass* look: sidebar, list and icon views, thumbnails, drag and drop, copy and paste with Finder, and a transfers panel.
- **Screen Mirror**: the live phone screen in a Mac window, controlled with the mouse and keyboard over **ADB** (USB debugging), with buttons for Back, Home, volume, power, unlock and more.

<p align="center">
  <img src="docs/images/macdroid-1.png" width="840" alt="Screen Mirror showing the lock screen of an ASUS ROG Phone 6 with the button column on the right, next to the Phone Browser window showing the folders of the phone's internal storage">
  <br>
  <sub>Screen Mirror (left) with the phone buttons, battery and free space in a column at the top right, and Phone Browser (right) with the phone's internal storage.</sub>
</p>

<p align="center">
  <img src="docs/images/macdroid-2.png" width="420" alt="MacDroid menu bar menu with the phone name, battery, free space, Phone Browser, Quick Open, Eject, Mirror Phone Screen, Settings, Quit and the app version">
  <br>
  <sub>The menu bar menu: phone status, Phone Browser, Quick Open, Mirror Phone Screen, and the app name, version and author.</sub>
</p>

## Features

### Menu bar
- Status icon that shows the phone state at a glance: no device, action needed on the phone, or connected. While files are being copied, the icon shows the progress.
- Menu with the device name, battery level, free space per storage, **Phone Browser** (⌘O), Quick Open (Camera, Download, Screenshots, Documents), running transfers, Eject, **Mirror Phone Screen…** (⇧⌘M), Settings and Quit. The app name, version and author are shown at the bottom.
- No Dock icon until a MacDroid window is open. System notifications when a phone connects and when a background transfer finishes.

### Device handling
- USB hot-plug detection through IOKit, without claiming the device.
- Recognises phones that are plugged in but not in *File transfer* mode (charging only, locked) and shows step-by-step instructions.
- Detects when macOS Image Capture (`ptpcamerad`) holds the phone and offers **Release Phone** to hand the connection to MacDroid.
- Recovers cleanly when a phone cannot be opened, instead of crashing inside libmtp/libusb.

### Phone Browser
- Standard macOS window with a title bar showing the phone name, for example *ROG_Phone6 · Phone Browser*.
- Floating glass sidebar with the device, its storages (free space and usage bar) and favourite folders: DCIM, Download, Pictures, Documents, Movies, Music.
- Toolbar with back and forward, view mode, sort menu, filter menu, New Folder, Copy to Mac, Delete, Mirror Phone Screen, transfers indicator and search.
- **Filter** by file type: Images, Videos and Other, with counts for the current folder (also *View › Show*, ⌃⌘1/2/3). Folders always stay visible; the status bar shows how many items the filter hides.
- **List view** (Name, Date Modified, Size, Kind) and **icon view** with thumbnails for images, videos (with a play badge) and PDFs.
- Folders first, natural name sorting, sort by name, date, size or kind.
- Native macOS file icons and localised *Kind* descriptions, clickable path bar, item count and free space.

### File operations
- Double-click opens folders; files open in their default macOS app.
- New Folder with inline rename, Rename, Duplicate, Get Info.
- Copy (⌘C), Cut (⌘X), Paste (⌘V) and Move Item Here (⌥⌘V) on the phone.
- Copy and paste **between Finder and the phone** in both directions. Files are downloaded only when you actually paste them.
- Drag and drop from Finder to the phone, from the phone to Finder or the Desktop, and between folders on the phone (⌥ to copy instead of move).
- Safety first: **Delete Permanently** and **drag-to-move** always ask for confirmation, with Cancel as the default button. MTP has no Trash.
- Name clashes: Replace, Keep Both, Skip or Stop, with *Apply to all*.
- Transfers popover with progress, speed, time left and cancel.

### Screen Mirror
- See the phone screen live on the Mac and control it with the mouse and keyboard. Open it from the menu bar (**Mirror Phone Screen…**, ⇧⌘M) or the phone button in the toolbar.
- Click to tap, drag to swipe, hold ⌥ while dragging to pinch, scroll with the wheel or trackpad. Right-click is Back, middle-click is Home.
- Type on the Mac keyboard, including Vietnamese and other input methods. ⌘C, ⌘X and ⌘V copy, cut and paste between the Mac and the phone.
- The window follows the phone's aspect ratio and rotation. A glass button column sits at the top right, beside the screen: Back, Home, Recent Apps, volume, power, unlock, notifications, rotate, screenshot, record, **Keep on Top** (pin: the window stays above other apps' windows) and **Phone Browser** (both work even while the mirror is not connected).
- **Battery** at the end of the column: the charge percentage under a battery icon, with a bolt while the phone charges. It turns red at 20% or less when not charging. Hover it for the charge state (charging, full, plugged in but not charging, on battery).
- **Free space** below it: a drive icon with the phone's free internal storage. It turns orange below 25% free and red below 10% free. Hover it for used, total and free size.
- **Screenshot**: the phone saves its own screenshot, and a PNG at the phone's resolution is saved on the Mac Desktop at the same time.
- **Record Screen** (record button or ⇧⌘R): saves the phone screen as an MP4 video on the Desktop, encoded by the Mac's hardware encoder. A red badge shows the recording time. If the phone rotates, the video keeps one size with black bars. Phone audio is recorded too.
- **Phone audio** (Android 11 or newer): sound from the phone plays on the Mac's speakers. While mirroring, the phone's own speaker is silent; it comes back when you close the mirror.
- **Unlock Phone** (lock button): Android hides the PIN pad from any mirror, so MacDroid wakes the phone, opens the lock screen and types your PIN for you. It types only after checking that the lock screen is really showing, and confirms the result. Optionally remember the PIN per phone in the macOS Keychain for one-click unlock (phones on a USB cable only); ⌥-click the button to enter a different PIN or forget the saved one.
- Needs **USB debugging** on the phone and `adb` on the Mac (see [Requirements](#requirements)). Nothing is installed on the phone: MacDroid copies a small service (scrcpy-server) to `/data/local/tmp` and runs it only while the mirror window is open.

### Settings
- Appearance: System, Light or Dark.
- Language: System default, English or Vietnamese.
- Open the browser automatically when a phone connects, Launch at Login, Show hidden files.

## Requirements

| | |
|---|---|
| **macOS** | 26 (Tahoe) or later, Apple silicon |
| **Phone** | Any Android phone that supports MTP (*File transfer* USB mode) |
| **Cable** | A USB cable that carries data, not a charge-only cable |
| **Screen Mirror only** | **USB debugging** turned on in *Developer options* on the phone, and `adb` on the Mac: `brew install --cask android-platform-tools` (Android Studio also installs it) |

> [!NOTE]
> Android File Transfer, OpenMTP and similar apps cannot share the phone with MacDroid. Quit them before connecting.

> [!WARNING]
> The current release DMG bundles libmtp and libusb from Homebrew, which are built for macOS 27, so the DMG runs on **macOS 27 or later** for now. Building from source works on macOS 26. Release builds are Apple silicon (arm64) only.

## Install

1. Download `MacDroid-<version>.dmg` from the releases.
2. Open the DMG and drag **MacDroid** onto the **Applications** folder.
3. Open MacDroid from Applications. It appears in the menu bar, not in the Dock.

> [!IMPORTANT]
> Release builds are currently signed ad hoc, not with an Apple Developer ID. The first time, macOS may say the app *cannot be verified*. Right-click MacDroid in Applications, choose **Open**, then **Open** again. Alternatively run:
>
> ```bash
> xattr -dr com.apple.quarantine /Applications/MacDroid.app
> ```

## Build from source

### 1. Install the tools

| Tool | Version | How to install |
|---|---|---|
| Xcode | 26 or later | Mac App Store, then run `sudo xcode-select -s /Applications/Xcode.app` and open Xcode once to accept the licence |
| Homebrew | latest | See [brew.sh](https://brew.sh) |
| Qt | 6.10 or later (6.12 recommended) | [Qt Online Installer](https://www.qt.io/download-qt-installer): select **Qt 6.12 › macOS**, plus **Developer and Designer Tools › CMake** and **Ninja** |
| CMake | 3.21 or later | Included with the Qt installer, or `brew install cmake` |
| Ninja | any | Included with the Qt installer, or `brew install ninja` |

### 2. Install the libraries

```bash
brew install libmtp pkg-config
```

This also installs **libusb**, which libmtp depends on. CMake finds both through `pkg-config`.

### 3. Get the source

```bash
git clone git@github.com:jasontuan84/macdroid.git
cd macdroid
```

### 4. Configure and build

Point `CMAKE_PREFIX_PATH` at your Qt installation. With the default Qt installer location:

```bash
export QT_PREFIX="$HOME/Qt/6.12.0/macos"
export PATH="$HOME/Qt/Tools/CMake/CMake.app/Contents/bin:$HOME/Qt/Tools/Ninja:$PATH"

cmake -S . -B build/debug -G Ninja \
      -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_PREFIX_PATH="$QT_PREFIX"
cmake --build build/debug
```

The app is built at `build/debug/MacDroid.app`. Start it with:

```bash
open build/debug/MacDroid.app
# or, to see the log and open the browser window right away:
build/debug/MacDroid.app/Contents/MacOS/MacDroid --show
```

> [!TIP]
> You can also open `CMakeLists.txt` in **Qt Creator** and build from there. Select the *Qt 6.12 for macOS* kit.

### 5. Build a release DMG

```bash
scripts/build-dmg.sh
```

The script builds a Release app, bundles Qt, libmtp and libusb with `macdeployqt`, signs the app and writes `releases/MacDroid-<version>.dmg`. The DMG opens with the app next to an Applications shortcut, ready to drag and drop.

| Variable | Default | Purpose |
|---|---|---|
| `QT_PREFIX` | `~/Qt/6.12.0/macos` | Qt installation used for the build and `macdeployqt` |
| `QT_TOOLS` | `~/Qt/Tools` | Location of the CMake and Ninja that come with Qt |
| `SIGN_IDENTITY` | `-` (ad hoc) | Set to `"Developer ID Application: Name (TEAMID)"` to sign with hardened runtime for notarization |

> [!NOTE]
> The first run asks for permission to control **Finder**: the script uses it to lay out the DMG window. Allow it in *System Settings › Privacy & Security › Automation*.

### Developer options

Debug builds accept a few extra command-line options:

| Option | Description |
|---|---|
| `--show` | Open the browser window at launch |
| `--mirror` | Open the Screen Mirror window at launch (with `--snapshot`, renders that window) |
| `--demo [grid]` | Show sample content without a phone (`grid` for icon view) |
| `--snapshot <file.png>` | Render the window to an image and quit |
| `--selftest` | Run an end-to-end MTP test (create, copy, move, rename, delete) against a connected phone |

## Usage

1. **Unlock the phone** and connect it to the Mac with a USB data cable.
2. On the phone, open the USB notification and choose **File transfer** (sometimes called *MTP* or *Transfer files*).
3. The MacDroid menu bar icon turns green. Click it and choose **Phone Browser**, or enable *Open automatically when a phone connects* in Settings.
4. Browse, open, copy and drag files as you would in Finder.
5. Click **Eject** in the sidebar or the menu before you unplug the phone.

### Screen Mirror

1. Turn on **USB debugging** on the phone once (see [Troubleshooting](#troubleshooting)) and install `adb` on the Mac: `brew install --cask android-platform-tools`.
2. Choose **Mirror Phone Screen…** in the menu bar menu (⇧⌘M), or click the phone button in the Phone Browser toolbar.
3. The first time, tap **Allow** in the *Allow USB debugging?* dialog on the phone. The window connects by itself as soon as the phone is ready.
4. Control the phone with the mouse and keyboard. If the phone is locked, click the lock button in the bar to unlock it.
5. Close the window to stop mirroring. The phone's settings are restored.

| Mouse / keyboard in Screen Mirror | Action on the phone |
|---|---|
| Click / drag | Tap / swipe (hold to long press) |
| ⌥ + drag | Pinch to zoom or rotate |
| Scroll wheel, trackpad | Scroll |
| Right-click / middle-click | Back / Home |
| Typing, input methods (Telex, ...) | Text in the focused field |
| ⌘C / ⌘X / ⌘V | Copy, cut, paste between Mac and phone |
| ⌘A, ⌘Z and other ⌘ shortcuts | Ctrl + key on the phone |

### Keyboard shortcuts

| Action | Shortcut |
|---|---|
| New Folder | ⇧⌘N |
| Copy / Cut / Paste | ⌘C / ⌘X / ⌘V |
| Move Item Here | ⌥⌘V |
| Mirror Phone Screen | ⇧⌘M (menu bar) |
| Start / stop screen recording | ⇧⌘R (Screen Mirror) |
| Delete Permanently | ⌘⌫ |
| Copy instead of move while dragging | Hold ⌥ |

## Troubleshooting

<details>
<summary><b>The phone is plugged in but MacDroid says it is not connected</b></summary>

- Unlock the phone and select **File transfer** in the USB notification. *Charging only* hides the files.
- Try another cable or port: many cables only carry power.
- Quit Android File Transfer, OpenMTP or any other MTP app.
</details>

<details>
<summary><b>"macOS Image Capture is using the phone"</b></summary>

macOS starts its Image Capture service (`ptpcamerad`) for phones and cameras, and it can grab the phone first. Click **Release Phone** in MacDroid. If it keeps happening, quit Image Capture and Photos, then unplug and reconnect the phone.
</details>

<details>
<summary><b>"Unlock your phone to allow access to its files"</b></summary>

Android shows no storage over MTP while the phone is locked. Unlock it; MacDroid picks up the storages automatically.
</details>

<details>
<summary><b>Screen Mirror asks to turn on USB debugging</b></summary>

Screen Mirror uses ADB, not MTP. On the phone, open *Settings › About phone* and tap *Build number* seven times, then turn on *USB debugging* in *Settings › System › Developer options*. When the phone asks *Allow USB debugging?*, tap **Allow** (select *Always allow from this computer*). Some phones need an extra switch: on Xiaomi, also turn on *USB debugging (Security settings)* so the mouse and keyboard work. Apps that block screenshots (banking, DRM video) show a black screen in the mirror. The lock screen PIN pad is hidden the same way since Android 12: use the **Unlock Phone** button, or type the PIN on the Mac keyboard and press Return.
</details>

<details>
<summary><b>macOS says MacDroid cannot be opened or verified</b></summary>

See the note in [Install](#install): right-click the app, choose **Open**, or remove the quarantine flag with `xattr`.
</details>

## Project structure

```text
.
├── CMakeLists.txt          Build configuration (Qt 6, libmtp, app icon, bundle)
├── cmake/                  Info.plist template and app icon generation
├── docs/                   App artwork and README screenshots
├── i18n/                   Qt translations (English, Vietnamese)
├── scripts/                Release DMG build and DMG background
├── third_party/scrcpy/     scrcpy-server 5.0.1 (Apache 2.0) for Screen Mirror
└── src/
    ├── app/                Application controller, settings, theme, self test
    ├── core/               MTP worker thread, USB monitor, transfer manager, ADB and Screen Mirror session
    ├── platform/           AppKit / Objective-C++ integration, libusb guard
    └── ui/                 Browser window, sidebar, views, menu bar, popovers
```

## Tech stack

- **C++20** and **Qt 6 Widgets** for the UI, with custom *Liquid Glass* widgets.
- **Objective-C++** (AppKit, IOKit, QuickLook Thumbnailing, UniformTypeIdentifiers, UserNotifications, ServiceManagement, VideoToolbox, Security) for native integration: menu bar, file icons, thumbnails, file promises, notifications and Launch at Login.
- **libmtp** on a dedicated worker thread, so the UI never blocks on USB.
- **Screen Mirror**: ADB with the scrcpy 5.0.1 protocol (Qt Network), hardware H.264 decoding with **VideoToolbox**, screen recording with **AVFoundation**, unlock secrets in the macOS **Keychain** (Security framework).

## Localisation

The UI is available in **English** (default) and **Vietnamese**. Translations live in `i18n/*.ts` and are compiled into the app at build time. To add a language, add a `.ts` file to `qt_add_translations` in `CMakeLists.txt` and translate it with Qt Linguist.

## Dependencies

| Library | Version used | License | Used for |
|---|---|---|---|
| [Qt](https://www.qt.io) (Core, Gui, Widgets, Network) | 6.12 | LGPL v3 / commercial | User interface, models and views, translations |
| [libmtp](https://libmtp.sourceforge.net) | 1.1.23 | LGPL 2.1 or later | MTP protocol: devices, storages, file operations |
| [libusb](https://libusb.info) | 1.0.30 | LGPL 2.1 or later | USB access used by libmtp |
| [scrcpy-server](https://github.com/Genymobile/scrcpy) | 5.0.1 | Apache 2.0 | Screen Mirror: runs on the phone, streams the screen and injects input |
| [adb](https://developer.android.com/tools/adb) (not bundled) | any recent | Apache 2.0 (Android Platform Tools) | Screen Mirror: talks to the phone over USB debugging |
| Apple system frameworks | macOS 26 SDK | Apple SDK | AppKit, IOKit, CoreFoundation, UniformTypeIdentifiers, QuickLookThumbnailing, UserNotifications, ServiceManagement, Security, VideoToolbox, AVFoundation, CoreMedia, CoreVideo |

Build tools: CMake, Ninja, pkg-config, Xcode (Clang, Swift, `iconutil`, `SetFile`) and Qt's `macdeployqt`.

The release DMG bundles Qt, libmtp and libusb as shared libraries, as their LGPL licenses allow.

## Acknowledgements

The Android robot is reproduced or modified from work created and shared by Google and used according to terms described in the [Creative Commons 3.0 Attribution License](https://creativecommons.org/licenses/by/3.0/).

Android is a trademark of Google LLC. MacDroid is an independent project and is not affiliated with or endorsed by Google or Apple.

## Author

<table>
  <tr>
    <td><img src="docs/images/icon.png" width="64" alt=""></td>
    <td>
      <b>Jason Tuan</b><br>
      Email: <a href="mailto:jasontuan.dev@gmail.com">jasontuan.dev@gmail.com</a><br>
      Website: <a href="https://tuanquynh.com">tuanquynh.com</a><br>
      GitHub: <a href="https://github.com/jasontuan84">@jasontuan84</a>
    </td>
  </tr>
</table>

See [CHANGELOG.md](CHANGELOG.md) for the release history.
