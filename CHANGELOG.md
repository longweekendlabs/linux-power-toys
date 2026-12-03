# Changelog

## [Unreleased]

### Changed

- Drag an icon to either side of another icon in the hidden-icons drawer to place it before or after that icon. An insertion line shows where it will land.
- Power has four modes, and each one sets the system profile, Turbo Boost and the Dell thermal mode together: Power Saver (Turbo off, Dell Quiet), Cool (Turbo off, Dell Cool), Balanced (Turbo on, Dell Balanced) and Gaming (Turbo on, Dell Balanced, 80 °C limit). Performance is gone: on a Dell G3 it ran exactly like Balanced. Power Saver used to leave Turbo on and reached 100 °C under load.
- Power starts in Cool with Turbo Boost off on supported laptops and uses Balanced when Cool is unavailable. Turning Power off returns it to Balanced.
- On computers without Turbo Boost control or a Dell Cool mode, Power no longer offers Cool, which would have run exactly like Balanced.

### Fixed

- Tray icons keep their saved positions when apps close and reopen, even if you reorder the tray while those apps are closed.
- The hidden-icons popup opens from the overflow arrow, and the blue highlight stays under the arrow.
- Gaming no longer lets the CPU reach 100 °C. It makes the CPU slow itself at 80 °C instead of 100 °C (Intel TCC offset). Every other mode returns the limit to what it was. The fans stay under Dell's own control in every mode.
- Gaming no longer pushes an idle desktop to 4.1 GHz. It keeps the balanced CPU hint, so Turbo Boost runs only when a game or other work needs it (idle: 54 °C instead of 63 °C on average).
- The boot service runs after the power profiles service so systemd applies the startup mode.
- Keep screen on now also stops Plasma's idle screen lock, which had been locking and turning off the display while Always Awake was on. Keep screen on is now on by default.
- Always Awake now keeps resetting the idle timer while Keep screen on is set, because Plasma could still lock the screen while the app held its request.
- The coffee cup, its menu and its tooltip now show the session once Plasma confirms it, including the chosen duration and end time.
- Settings no longer lists "System profile Balanced" under Cool or Gaming, and Power re-reads Turbo Boost and the Dell thermal mode every 15 seconds, so changes made elsewhere show up.
- Quitting or restarting no longer crashes while Touchpad Edges is running.
- Upgrading the package now restarts the running toolbox into the new version, keeping an active Always Awake session.

### Added

- Cleaner runs BleachBit once a day with the options you tick in BleachBit. It runs at your first sign-in of the day, before Plasma starts your apps, so browsers and other apps are still closed and nothing has to quit. On days the computer stays on, it can also run at 05:00 and skip apps that are open. Settings shows a preview of how much would be removed, a Clean now button, and the result of the last clean. The record keeps totals only, never file names. BleachBit must be installed.
- The Power tray menu, its tooltip and Settings show live CPU and GPU temperature, CPU clock and fan speeds.
- Quit Linux Power Toys from the toolbox tray menu. Your tool choices stay as they are for the next login.
- The Always Awake menu and tooltip name any other app that is keeping the computer awake, such as Topivo or a video player. Plasma combines every request, so turning Always Awake off does not cancel theirs.

## [0.2.1] - 2026-11-16

### Added

- Open About from Settings for the app version, LWL website, GitHub repository, feedback, and the MIT license.

- Keep your computer awake from the coffee-cup tray menu, with timed and indefinite modes and a separate display switch.
- Drag tray icons into or out of the Drawer, and reorder icons directly on the Plasma panel.
- Switch Fedora power profiles from the tray. Supported Dell systems also show Cool and Gaming.
- Use the left touchpad edge for brightness and the right edge for volume on supported KDE Wayland sessions.
- Save one administrator approval per account for Dell presets and touchpad controls.
- Choose whether Linux Power Toys starts silently at KDE login.
- See Cleaner marked In development in Settings.

### Changed

- Add screenshots of the Settings pages, tray menus, and open Drawer to the README.
- Click either mouse button on the Power icon to open the profile menu. Open settings is available in the menu.
- The Power icon shows a distinct symbol and color for each confirmed active profile.

### Fixed

- Enable Tray Icon Drawer on Fedora 45 with the matching companion RPM. Sign out and back in after installation so Plasma loads it.
