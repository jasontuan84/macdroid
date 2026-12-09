# Changelog

All notable changes to MacDroid are documented in this file.
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and the project uses [Semantic Versioning](https://semver.org/).

- Author: Jason Tuan
- Email: jasontuan.dev@gmail.com
- Website: https://tuanquynh.com

## [Unreleased]

## [1.4.0] - 2026-12-09

### Added

- **File type filter** in Phone Browser: a Filter button next to Sort By
  opens a menu with **Images**, **Videos** and **Other** (all checked by
  default), each with its count in the current folder, and **Show All**.
  The list updates at once, without reading the folder from the phone again.
  The same choices are in *View › Show* with ⌃⌘1, ⌃⌘2 and ⌃⌘3.
  - Folders always stay visible, so every folder can still be opened.
  - The last checked type cannot be unchecked.
  - The filter combines with search, and selected files that the filter
    hides are deselected, so Copy and Delete act only on visible files.
  - While filtering, the button icon is filled in the accent color and the
    status bar shows how many items the filter hides. A folder with nothing
    left shows "No items match the filter" with a **Show All** button.
  - The choice is saved and applies to every folder.
- **Keep on Top** in the Screen Mirror button column: a pin button keeps the
  mirror window above other apps' windows, also over full-screen apps. Click
  it again to turn it off. The choice is saved, and it works without a
  mirror connection.

## [1.3.0] - 2026-12-08

### Added

- **Battery** in the Screen Mirror button column: a battery icon with the
  charge percentage below it, read over ADB (`dumpsys battery`) every 10
  seconds. A bolt shows while the phone charges or is full (green); the icon
  turns red at 20% or less when not charging. The tooltip gives the
  percentage and the state: charging, fully charged, plugged in but not
  charging (for example with a charge limit or bypass charging), or on
  battery.

### Changed

- The Screen Mirror buttons moved from a bar below the screen to a compact
  glass column at the top right, beside the screen. The window adds the
  column's width when it fits the phone screen, and is never shorter than
  the column.
- The storage ring is replaced by a drive icon with the **free space** below
  it (for example "5.3 GB"). Icon and text turn orange below 25% free and red
  below 10% free; the tooltip still gives used, total and free size.

## [1.2.0] - 2026-12-08

### Added

- **Record Screen** in Screen Mirror: the record button in the bar (or ⇧⌘R)
  records the phone screen to an H.264 MP4 on the Desktop, named
  after the phone and the time. A red badge shows the elapsed time; a
  notification confirms the saved file. Encoding uses the Mac's hardware
  encoder (AVFoundation); if the phone rotates, the video keeps its size and
  fits the rotated screen with black bars, so one recording is one file.
  Recording stops and keeps the file when the phone disconnects or the window
  closes. Phone audio is recorded too, as AAC in the same file.
- **Screenshot** in Screen Mirror now also saves a PNG of the phone screen
  on the Mac Desktop, besides the copy the phone keeps.
- **Phone audio** in Screen Mirror (Android 11 or newer): what the phone plays
  comes out of the Mac's speakers, with low latency (raw PCM over USB,
  AVAudioEngine). While mirroring, the phone's own speaker is silent; it
  comes back when the mirror closes. On Android 10 or older the mirror runs
  without sound.
- **Phone Browser button** (folder icon) at the right end of the Screen
  Mirror bar: opens the Phone Browser window, even while the mirror is not
  connected.
- **Storage ring** at the end of the Screen Mirror bar: a donut chart of the
  phone's used internal storage with the used percentage inside. Its color
  follows the free space left: green, orange below 25% free, red below 10%
  free. The tooltip gives used, total and free size; it refreshes every 30
  seconds.

### Changed

- The Screen Mirror button bar has 12 px of space above and below it again.
- Without a mirror connection only the phone controls in the bar are
  disabled; the Phone Browser button stays usable.

### Developer

- `--snapshot` waits `SNAP_MS` milliseconds before rendering when that
  environment variable is set (default 2500), so a live mirror can be
  captured.

## [1.1.0] - 2026-12-08

### Added

- **Screen Mirror**: see and control the phone screen from the Mac over USB.
  Open it from the menu bar (*Mirror Phone Screen…*, ⇧⌘M) or the new phone
  button in the browser toolbar.
  - Live screen with hardware H.264 decoding (VideoToolbox); the window follows
    the phone's aspect ratio and rotation.
  - Mouse as a finger: click to tap, drag to swipe, ⌥-drag to pinch, scroll to
    scroll, right-click for Back, middle-click for Home.
  - Keyboard typing, including macOS input methods such as Vietnamese Telex.
    ⌘C / ⌘X / ⌘V copy, cut and paste between the Mac and the phone.
  - Buttons for Back, Home, Recent Apps, volume, power, unlock, notifications,
    rotate and screenshot, in a glass bar right below the screen and as wide
    as it.
  - **Unlock Phone** button: wakes the phone, opens the PIN pad and types the
    PIN or password, then checks that the phone is unlocked. Android hides the
    PIN pad from the mirror (secure window), but input still reaches it. The
    PIN can be remembered per phone in the macOS Keychain for one-click unlock
    (⌥-click to enter a different one); it is never written to settings or logs.
    The PIN is typed only after a fresh check shows a lock screen that is awake
    and not covered by another window, and a saved PIN is only used for the
    same phone (serial and model) on a USB cable.
  - Step-by-step help when USB debugging is off or not yet allowed; the window
    connects as soon as the phone is ready.
  - Uses ADB and the unmodified scrcpy-server 5.0.1 (Apache 2.0, in
    `third_party/scrcpy`), pushed to `/data/local/tmp` while mirroring. No app
    is installed on the phone.

### Changed

- The menu bar item *Open MacDroid* is now *Phone Browser*, and the menu ends
  with the app name, version and author.
- The Phone Browser window has a standard macOS title bar
  ("<phone> · Phone Browser"), like the Screen Mirror window.
- README screenshots show Screen Mirror next to Phone Browser, and the menu
  bar menu.

### Notes

- Screen Mirror needs USB debugging on the phone and `adb` on the Mac
  (`brew install --cask android-platform-tools`); `adb` is not bundled.

## [1.0.2] - 2026-11-25

### Fixed

- Drag and drop with Finder could stop working. If macOS did not start the
  drag session for files dragged out of MacDroid, the app kept treating every
  later drag as an internal move, so files dropped from Finder were silently
  ignored. The internal drag state is now cleared when no session starts.

## [1.0.1] - 2026-11-16

### Added

- App icon, generated at build time from `docs/app-icon.png` on a macOS-style
  rounded square.
- `scripts/build-dmg.sh` builds a Release DMG in `releases/`: the app with Qt,
  libmtp and libusb bundled, an Applications shortcut to drag the app onto,
  a background with an arrow, and the app icon on the volume and the file.

### Changed

- Moving items by dragging them onto another folder on the phone now asks for
  confirmation (Cancel is the default button), so a quick or accidental drag
  does not reorganise the phone.

### Fixed

- New Folder: the name field opened and closed again right away. A second,
  automatic reload of the folder reset the list while the name was being
  edited. Automatic reloads now wait until editing ends, and the name field
  gets keyboard focus.
- The browser window could not be moved. Its content was pushed below a
  32 px title bar "safe area", so drags in the title bar area never reached
  the toolbar or sidebar. The content now fills the whole window and window
  drags are handed to macOS (smooth, works across displays, supports edge
  tiling).
- Crash when a phone could not be opened (busy, held by Image Capture or a
  stale session): libmtp reset the USB device and libusb then crashed on the
  re-enumerated handle. MacDroid now skips that reset and shows the normal
  "phone is busy" screen instead.

## [1.0.0] - 2026-11-16

First release: an Android file browser for macOS 26 (Tahoe) and later that
talks to the phone over USB using MTP. Built with Qt 6.12 (Widgets) and a small
Objective-C++ layer for AppKit integration.

### Added

- **Menu bar extra**
  - Status icon with three states: no device (outline), action needed on the
    phone (exclamation) and connected (green phone with a check mark). While
    files are being copied, the green icon shows the progress.
  - Menu with device name, battery level, free space per storage, Open
    MacDroid, Quick Open (DCIM/Camera, Download, Pictures/Screenshots,
    Documents), running transfers, Eject, Settings and Quit.
  - Runs without a Dock icon; the Dock icon appears only while the browser
    window is open.
  - System notification when a phone connects and when a transfer finishes in
    the background.
- **Device detection**
  - USB hot-plug through IOKit, without claiming the device.
  - Recognises phones that are plugged in but not in "File transfer" mode
    (charging only, locked) and shows step-by-step instructions.
  - Detects when macOS Image Capture (`ptpcamerad`) holds the phone and offers
    a "Release Phone" action that hands the connection to MacDroid.
- **Browser window** (Finder-like, Liquid Glass style)
  - Floating glass sidebar with device, storages (free space and usage bar)
    and favourite folders (DCIM, Download, Pictures, Documents, Movies, Music).
  - Toolbar with back/forward, view mode, sort menu, New Folder, Copy to Mac,
    Delete, transfers indicator and search.
  - List view with Name, Date Modified, Size and Kind columns, and Grid view
    with large icons.
  - Folders are always listed before files; natural name sorting; sort by
    name, date modified, size or kind, ascending or descending.
  - Thumbnails in Grid view for images, videos (with play badge) and PDFs,
    generated lazily for visible items and cached on disk.
  - Native macOS file icons and localised "Kind" descriptions.
  - Path bar with clickable breadcrumbs and an item count / free space status.
  - Clean "Connect an Android phone" screen while no phone is connected.
- **File operations**
  - Double-click opens folders; files open in their default macOS app.
  - New Folder (with inline rename), Rename, Duplicate, Get Info.
  - Delete Permanently with confirmation (MTP has no Trash).
  - Copy (⌘C), Cut (⌘X), Paste (⌘V) and Move Item Here (⌥⌘V) on the phone.
  - Copy files from Finder and paste them into the phone.
  - Copy items on the phone and paste them in Finder or on the Desktop; files
    are downloaded only when actually pasted.
  - Drag & drop from Finder to the phone, from the phone to Finder/Desktop
    (file promises), and between folders on the phone (move, ⌥ to copy).
  - Copy to Mac… to a chosen folder.
  - Replace / Keep Both / Skip / Stop when names clash, with "Apply to all".
  - Transfers popover with progress, speed, time left and cancel.
- **Settings**
  - Appearance: System, Light or Dark, applied immediately.
  - Language: System default, English or Vietnamese.
  - Open the browser automatically when a phone connects.
  - Launch at Login.
  - Show hidden files.
- **Localisation**: English (default) and Vietnamese.

### Developer

- Debug builds support `--demo [grid]` (sample content, no phone needed),
  `--snapshot <png>` (render the window to an image) and `--selftest`
  (end-to-end MTP file operation test against a connected phone).
