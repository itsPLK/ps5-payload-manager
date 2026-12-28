## v0.6.7
- Rebuilt with latest SDK (FW 14.42 support)

**Full Changelog**: [v0.6.6...v0.6.7](https://github.com/itsPLK/ps5-payload-manager/compare/v0.6.6...v0.6.7)

## v0.6.6

### 🛠️ Bug Fixes
* **"Service Restored" Notifications**: Removed the web server health check added in v0.6.4. On some setups it kept restarting the server and showing "Service Restored" every few seconds ([#190](https://github.com/itsPLK/ps5-payload-manager/issues/190)).
* **Stuck "Could not resolve hostname"**: Fixed DNS lookups staying broken after one failure when the secondary DNS is set to `127.0.0.2` (common in NanoDNS setups) ([#183](https://github.com/itsPLK/ps5-payload-manager/issues/183), [#186](https://github.com/itsPLK/ps5-payload-manager/pull/186)).

**Full Changelog**: [v0.6.5...v0.6.6](https://github.com/itsPLK/ps5-payload-manager/compare/v0.6.5...v0.6.6)

## v0.6.5

### 🚀 Features & UX Improvements
* **Payload API**: Other payloads can now check for and install their own updates, and start installed payloads, through a small HTTP API (`/api/v1/`) instead of touching Payload Manager's files. Updates come from the same catalog the payload was installed from. It can be turned off with the new **Payload API** setting. See [PAYLOAD_API.md](PAYLOAD_API.md) for details ([#170](https://github.com/itsPLK/ps5-payload-manager/issues/170)).
* **New Payload Categories**: Added translations for the **Games**, **Files & Saves** and **Monitoring & Debugging** categories used by the official repository.

**Full Changelog**: [v0.6.4...v0.6.5](https://github.com/itsPLK/ps5-payload-manager/compare/v0.6.4...v0.6.5)

## v0.6.4

### 🚀 Features & UX Improvements
* **Go Home After Autoload**: Added an optional **Go Home After Autoload** setting, disabled by default. About 3 seconds after all payloads load successfully, Payload Manager goes to the PS5 home screen and the browser closes. It only applies when Payload Manager opened the browser itself, and the browser stays open if any payload fails or is skipped ([#145](https://github.com/itsPLK/ps5-payload-manager/issues/145)).
* **New Language**:
  * **Hungarian** (thanks to isty1974)

### 🛠️ Bug Fixes
* **Unreadable Payload Folders**: A single unreadable payload folder (for example on a damaged storage block) no longer empties the payload list, breaks autoload, or makes installs fail with "Failed to scan installed slots". Such folders are now skipped and named in the logs ([#151](https://github.com/itsPLK/ps5-payload-manager/issues/151), [#168](https://github.com/itsPLK/ps5-payload-manager/issues/168)).
* **Payloads After elfldr in Autoload**: Payloads launched right after elfldr in the autoload sequence no longer fail with "0 bytes sent". Launching elfldr replaces the running loader, and Payload Manager now retries the connection for up to 5 seconds while the new one starts ([#154](https://github.com/itsPLK/ps5-payload-manager/issues/154)).
* **Web Server Health Check**: Payload Manager now checks every few seconds that its web server still responds and restarts it if it doesn't, including when it failed to start earlier. This should fix rare cases where it stayed unreachable, for example after waking from Rest Mode until the network was toggled ([#166](https://github.com/itsPLK/ps5-payload-manager/issues/166)).
* **Wake-up Notification**: Fixed an extra server restart and an "IP: 0.0.0.0" notification while the network reconnects after Rest Mode.
* **Updates Pinned in Get Payloads**: Payloads with an available update are pinned to the top of **Get Payloads** again in every sort mode. This was lost in v0.6.0 ([#165](https://github.com/itsPLK/ps5-payload-manager/issues/165), [#162](https://github.com/itsPLK/ps5-payload-manager/pull/162), thanks to [Dang3rZone](https://github.com/Dang3rZone)).

### 📖 Documentation
* Added an **Autoload** section to the README explaining delays and where to place elfldr in the sequence.

**Full Changelog**: [v0.6.3...v0.6.4](https://github.com/itsPLK/ps5-payload-manager/compare/v0.6.3...v0.6.4)

## v0.6.3

### 🛠️ Bug Fixes
* Hotfix for v0.6.2: fixed emojis not appearing on PS5.

**Full Changelog**: [v0.6.2...v0.6.3](https://github.com/itsPLK/ps5-payload-manager/compare/v0.6.2...v0.6.3)

## v0.6.2

### 🚀 Features & UX Improvements
* **Autoload Return to Dashboard**: Added an optional **Return After Autoload** setting, disabled by default, to return to the dashboard about 3 seconds after all payloads load successfully. Results stay visible if any payload fails or is skipped ([#123](https://github.com/itsPLK/ps5-payload-manager/issues/123)).
* **Dashboard Icon Setting**: Added an option to hide payload icons on the dashboard, leaving more space for text while keeping card sizes unchanged. Icons remain visible in **Get Payloads** ([#131](https://github.com/itsPLK/ps5-payload-manager/issues/131)).
* **Release Details**: Added a collapsible **Release details** section above the README on payload details pages. Release notes are fetched directly from GitHub for the release tag or version offered by the payload catalog ([#133](https://github.com/itsPLK/ps5-payload-manager/issues/133)).
* **New Languages**:
  * **Traditional Chinese**
  * **Romanian**

### 🛠️ Performance & Bug Fixes
* **Smaller ELF**: Replaced bundled emoji artwork with Twemoji images loaded from a version-pinned public CDN, reducing the payload size. Downloaded emoji are cached for offline reuse ([#130](https://github.com/itsPLK/ps5-payload-manager/issues/130)).
* **Mobile Upload Controls**: Fixed the upload button appearing outside the visible area in portrait mode. Repository controls now wrap to fit narrow screens, including when search is open ([#126](https://github.com/itsPLK/ps5-payload-manager/issues/126)).
* **Payload Icon Caching**: Payload icons and catalog metadata now persist across browser sessions, so cached icons appear immediately when reopening the app instead of waiting for a catalog refresh.

**Full Changelog**: [v0.6.1...v0.6.2](https://github.com/itsPLK/ps5-payload-manager/compare/v0.6.1...v0.6.2)

## v0.6.1

### 🛠️ Backend & Bug Fixes
- Restored automatic Disc Player termination on startup for BD-JB users, which was removed in v0.6.0.  
This is still useful for users on older BD-JB autoloader builds (lower than v1.4.0).

**Full Changelog**: [v0.6.0...v0.6.1](https://github.com/itsPLK/ps5-payload-manager/compare/v0.6.0...v0.6.1)

## v0.6.0

### 🚀 Features & UX Improvements
* **Repository Browser Overhaul**: Rebuilt **Get Payloads** into a full store experience with a card grid, search, source filtering, and live install status badges.
* **Payload Details**: Added a dedicated details page showing payload README documentation and version info.
* **Cross-Browser Favorites**: Dashboard favorites are now stored on the console, keeping your favorites and custom order synced across all browsers and devices.
* **Controller & History Navigation**: Pressing Back / Circle on your PS5 controller or browser now closes modals, details, and edit modes instead of exiting the browser. Added URL links for direct navigation.
* **UI Polish & Quality of Life**: Refreshed Autoload screen styling with improved auto-saving, redesigned payload launch overlay, support for custom repository payload icons and source badges, and cleaner notification toasts.
* **New Language**:
  * **Dutch** (thanks to JensJ56)
* **Translations**: Updated localization files across all 17 supported languages.

### 🛠️ Backend & Bug Fixes
* **Autoload Network Resilience**: Fixed repository network timeouts on boot delaying the autoload sequence ([#109](https://github.com/itsPLK/ps5-payload-manager/pull/109), thanks to [kianborg](https://github.com/kianborg)).
* **Fresh PS5 Install Fix**: Fixed installer failing on brand new PS5 systems ([#108](https://github.com/itsPLK/ps5-payload-manager/issues/108)).
* **Security & Verification**: Added checksum verification for repository downloads and restricted actions to POST requests with origin validation.
* **Stability Improvements**: Resolved crashes with large repository catalogs, improved memory handling, fixed connection cleanup, and other minor stability improvements and bug fixes.

**Full Changelog**: [v0.5.2...v0.6.0](https://github.com/itsPLK/ps5-payload-manager/compare/v0.5.2...v0.6.0)

## v0.5.2
- Rebuilt with latest SDK

## v0.5.1

### 🚀 Features & UX Improvements
* **Translations**: Updated localization files across supported languages.
* **New Languages**:
  * **Arabic** (thanks to mohamad.z.k28, abdoulacadat, DumDum143, HoussamLovy, c0ncerta, sgs2ofameer)
  * **Thai** (thanks to Modmycon, hpokemon776)

**Full Changelog**: [v0.5.0...v0.5.1](https://github.com/itsPLK/ps5-payload-manager/compare/v0.5.0...v0.5.1)

## v0.5.0

### 🚀 Features & UX Improvements
* **Payload Favorites / Pinning**: Added support for pinning favorite payloads to the top of the dashboard with a dedicated edit mode ([#65](https://github.com/itsPLK/ps5-payload-manager/pull/65), thanks to @techsociology).
* **Payload Launch Indicator**: Introduced a visual checkmark indicator for payloads launched during the active session ([#44](https://github.com/itsPLK/ps5-payload-manager/issues/44)).
* **New Languages**:
  * **French** (thanks to Oblik20, Chronoss)
  * **Japanese** (thanks to Jane101KR)
  * **Korean** (thanks to Jane101KR)
* **Translations**: Updated localization files across supported languages.

### 🛠️ Backend & API Updates
* **Launch History Tracking**: Added an in-memory session payload history manager and `/history_list` endpoint to track executed payloads.

**Full Changelog**: [v0.4.2...v0.5.0](https://github.com/itsPLK/ps5-payload-manager/compare/v0.4.2...v0.5.0)

## v0.4.2

### 🚀 Features & UX Improvements
* **System Language Support**: Added a "System Default" option in Settings to dynamically follow the OS/browser language ([#69](https://github.com/itsPLK/ps5-payload-manager/pull/69)).
* **New Languages**:
  * **German** (thanks to xEasy4Breezy)
  * **Persian** (thanks to Epinor)
  * **Spanish** (thanks to Slayver95, kXmpX)
  * **Turkish** (thanks to Sezar61)
  * **Ukrainian** (thanks to Mikeeee)

### 🛠️ Backend & Bug Fixes
* **Build Script**: Fixed an issue where translation files could sometimes be missing when compiling releases from source (thanks to @owendswang).

**Full Changelog**: [v0.4.1...v0.4.2](https://github.com/itsPLK/ps5-payload-manager/compare/v0.4.1...v0.4.2)

## v0.4.1
### 🚀 Features & UX Improvements
* **Translations**: Updated existing translations and added new languages.
* **New Languages**:
  * **Italian** (thanks to Leon90)
  * **Portuguese (Brazilian)** (thanks to matmarson, slipttees, marcusvrb)
  * **Russian** (thanks to Akela-1979)

**Full Changelog**: [v0.4.0...v0.4.1](https://github.com/itsPLK/ps5-payload-manager/compare/v0.4.0...v0.4.1)

## v0.4.0

### 🚀 Features & UX Improvements
* **Translations**: Added localization support (i18n) for the web dashboard.
* **New Languages**: 
  * **Chinese Simplified** (thanks to @owendswang)
  * **Polish**

### 🛠️ Backend & Bug Fixes
* **Static Linking**: Statically link third-party dependencies in the build script to prevent dynamic linking issues (thanks to @owendswang in [#66](https://github.com/itsPLK/ps5-payload-manager/pull/66)).

**Full Changelog**: [v0.3.3...v0.4.0](https://github.com/itsPLK/ps5-payload-manager/compare/v0.3.3...v0.4.0)

## v0.3.3

### 🚀 Features & UX Improvements
* **Cloud Repository Search & Sort**: Added search functionality and sorting options (Category, Update Time, Name) to the Cloud Repository view. Sort preferences are persisted across sessions.
* **Custom Payload Categories**: Added support for custom payload categories in third-party repositories and increased source limits.
* **Media App Category**: Moved the Payload Manager launcher icon to the "Media" tab on the PS5 home screen to keep the Games tab clean (thanks to @lucaszhongsj).  
  *Note: You may need to remove your existing Payload Manager shortcut from the home screen first for the new one to correctly appear in the Media tab.*
* **Repository Version Display**: When a custom repository explicitly defines a version, the frontend now displays it instead of trying to guess it from the filename (thanks to @lucaszhongsj).

### 🛠️ Backend & Bug Fixes
* **Standby Recovery**: Fixed an issue where the HTTP server would become unresponsive after waking the console from Rest Mode or dropping the network connection. The daemon now cleanly restarts the socket to recover the connection (fixes [#61](https://github.com/itsPLK/ps5-payload-manager/issues/61)).
* **SSL Verification Fixes**: Resolved intermittent SSL verification failures with mbedTLS and added a fallback to insecure downloads on SSL verification failure (fixes [#42](https://github.com/itsPLK/ps5-payload-manager/issues/42)).
* **App Installer Cleanup**: Added missing termination calls for the application installer utility (`sceAppInstUtil`) to ensure it closes properly.
* **iOS File Upload**: Removed the `accept` attribute on the file input to help mitigate an issue where payloads were greyed out for some iOS users ([#39](https://github.com/itsPLK/ps5-payload-manager/issues/39)).

**Full Changelog**: [v0.3.1...v0.3.3](https://github.com/itsPLK/ps5-payload-manager/compare/v0.3.1...v0.3.3)

## v0.3.1

- Fixed an issue where installed payloads were not showing on the dashboard for some users ([#28](https://github.com/itsPLK/ps5-payload-manager/issues/28)).
- Restored the USB scanning limit strictly to the root level.
- Added options to copy instead of move when importing payloads from USB.

**Full Changelog**: [v0.3.0...v0.3.1](https://github.com/itsPLK/ps5_next_menu/compare/v0.3.0...v0.3.1)

## v0.3.0

### 🚀 Features & UX Improvements
* **Multi-Source Payload Repositories**: Added support for adding, removing, and reordering third-party payload repository URLs via a new **Manage Sources** settings view. Payloads within the **Storage Hub** are now grouped by source with dedicated catalogs and origin badges. ([f4c76fb](https://github.com/itsPLK/ps5_next_menu/commit/f4c76fb))
* **Active Processes Management**: Added a dedicated **Active Processes** dashboard tab to view real-time processes, PIDs, and memory footprint, with support for terminating them via SIGKILL. ([631e7de](https://github.com/itsPLK/ps5_next_menu/commit/631e7de))
* **Alphabetical Sorting & Repository Polish**: As the payload repository grew larger, sorting by payload update date became cluttered. Repository payloads are now sorted alphabetically by name (with available updates pinned to the top), and also display payload version/update information. ([293f44b](https://github.com/itsPLK/ps5_next_menu/commit/293f44b))
* **UI & Mobile Layout Polish**:
  * Optimized card layouts on mobile to eliminate wasted vertical space and prevent overlapping text on narrow viewports. ([af72c9b](https://github.com/itsPLK/ps5_next_menu/commit/af72c9b))
  * Refined Settings, Log Viewer, and Manage Sources UI elements to fit narrower viewports and mobile screens. ([b3fe1b5](https://github.com/itsPLK/ps5_next_menu/commit/b3fe1b5))

### 🛠️ Backend, Performance & Refactoring
* **Daemon Codebase Decomposition**: Decomposed monolithic `main.c` and `payload_mgr.c` into 8 separate, single-responsibility modules (`http_server`, `repository`, `sources`, `config`, `log_server`, `json_helpers`, `sha256`, and `process_mgr`) for easier maintainability. ([2189ee9](https://github.com/itsPLK/ps5_next_menu/commit/2189ee9))
* **Disc Player Kill (for BD-JB users)**: Reduced total wait time from 8s to 2s during the disc player suspension process. ([7a001e4](https://github.com/itsPLK/ps5_next_menu/commit/7a001e4))
* **Log Polish**: Polling-related logs (`/list_payloads`, etc.) are now muted under normal operating conditions to prevent spamming output, and explicit logs are printed for process kill requests. ([0bf2b5e](https://github.com/itsPLK/ps5_next_menu/commit/0bf2b5e))

### ⚙️ Documentation & Polish
* **Custom Repositories Guide**: Created a comprehensive documentation guide (`CUSTOM_REPOSITORIES.md`) explaining the JSON structure required to host third-party payload repositories. ([0e0a434](https://github.com/itsPLK/ps5_next_menu/commit/0e0a434))

**Full Changelog**: [v0.2.0...v0.3.0](https://github.com/itsPLK/ps5_next_menu/compare/v0.2.0...v0.3.0)

## v0.2.0

### 🚀 Features & UX Improvements
* **Sidebar State Persistence**: The sidebar's expanded/collapsed state is now persisted in `localStorage` across page reloads. ([7570084](https://github.com/itsPLK/ps5_next_menu/commit/7570084))
* **Settings Page Redesign**: Updated `SettingsView` layout to a responsive grid for better visual alignment and UI consistency. ([2e7de34](https://github.com/itsPLK/ps5_next_menu/commit/2e7de34))
* **UX & Navigation Enhancements**:
  * Added automatic scrolling to the **USB Storage** section when clicking the redirect button in the Autoload section. ([6d14acf](https://github.com/itsPLK/ps5_next_menu/commit/6d14acf))
  * Added automatic scrolling to the top of the main container when changing views. ([75b20ce](https://github.com/itsPLK/ps5_next_menu/commit/75b20ce))
* **Visual Polish**:
  * Added dedicated favicon and application icons. ([c8c380b](https://github.com/itsPLK/ps5_next_menu/commit/c8c380b))
  * Fixed alignment and spacing on the `DonateView`. ([10c4233](https://github.com/itsPLK/ps5_next_menu/commit/10c4233))
  * Refined download modal title. ([7dee294](https://github.com/itsPLK/ps5_next_menu/commit/7dee294))

### 🛠️ Backend & Bug Fixes
* **Directory Cleanup**: Empty directories are now automatically cleaned up after deleting a payload (fixes [#24](https://github.com/itsPLK/ps5-payload-manager/issues/24)). ([5ff5295](https://github.com/itsPLK/ps5_next_menu/commit/5ff5295))
* **USB Payload Loading**: Fixed loading and scanning payloads from the root directory of a USB drive, limiting root scans strictly to the root level. ([bfc4d09](https://github.com/itsPLK/ps5_next_menu/commit/bfc4d09))
* **Daemon Reliability**: Daemon startup now safely replaces existing instances. ([a34ecff](https://github.com/itsPLK/ps5_next_menu/commit/a34ecff))
* **Error Reporting**: Improved launch error reporting back to the user when a payload fails to execute. ([38b1124](https://github.com/itsPLK/ps5_next_menu/commit/38b1124))
* **Log Reduction**: Removed verbose payload scanning status logs under normal operating conditions to prevent spam. ([0380757](https://github.com/itsPLK/ps5_next_menu/commit/0380757))

### ⚙️ CI/CD & Build System
* **GitHub Releases**: Added an on-demand automated release workflow (`release.yml`) to compile, package, and upload the build ELF binary. ([10b786b](https://github.com/itsPLK/ps5_next_menu/commit/10b786b))
* **Docker Build Strategy**: Migrated the SDK image reference to a dedicated `ps5-payload-sdk-pldmgr` tag to avoid image conflicts. ([cfba6b8](https://github.com/itsPLK/ps5_next_menu/commit/cfba6b8))
* **Build Portability**: Made frontend build scripts (`sed` commands) compatible and portable across macOS and Linux environment hosts. ([54c2728](https://github.com/itsPLK/ps5_next_menu/commit/54c2728))
* **Script Housekeeping**: Removed deprecated curl shutdown steps from `deploy.sh`. ([1ebcf98](https://github.com/itsPLK/ps5_next_menu/commit/1ebcf98))

**Full Changelog**: [v0.1.1...v0.2.0](https://github.com/itsPLK/ps5_next_menu/compare/v0.1.1...v0.2.0)

## v0.1.1

- Resolved legacy WebKit (PS5 4.03 / Safari 12) compatibility bugs.
- Improved autoload countdown synchronization.


## v0.1.0

- Initial release
