[简体中文](README.md) · **English**

# Yunji (孕记)

By [lydanne](https://github.com/lydanne) · [Application source](https://github.com/Lydanne/passport-yd)

Yunji is an offline fetal movement and contraction tracker for FoloToy AI Passport. It uses the 240×320 display and three function buttons, saves entries to the second, and transfers backups to a phone or computer through a temporary hotspot. [Baseline source · Fetal Movement Tracker v0.5.2](https://github.com/Lydanne/passport-td/tree/v0.5.2-passport-td)

![Yunji home, today's statistics, record details, menu, seven-day trend, and settings](docs/assets/yunji-interface.png)

_Sample records in the previous firmware interface._

## Recording and statistics

1. When prompted to set the clock, hold Up to [sync from a phone](#sync-time-from-a-phone) or press OK to set it manually. Use Up and Down to select a date or time field and OK to edit and confirm. Select Save Time and press OK at the start of the minute.
2. On Home, press Up to start timing a fetal movement or Down to start timing a contraction. Both timers can run at once. A second short press leaves the original timer running. Hold the corresponding button to finish and save one entry. Holding it with no timer running records a 0-second event with the same start and end time. Home shows both timers, today's, yesterday's and the past hour's counts, and the latest records. A tone plays after a successful save when sound is on.
3. Hold OK on Home to open the menu. The first three items are Undo Latest Entry, Today's Statistics, and Seven-Day Trend. The undo confirmation shows the latest saved event. Press OK to confirm. Hold OK for about 0.5 seconds and release it to go back.
4. Today's Statistics displays fetal movement bars and a contraction line on one chart. Use Up for the full day and Down for the last 60 minutes. The full-day chart shows the peak hour for fetal movement and progress toward the daily reference. Both charts show average durations, the first and last start times, and the start-to-start interval between the two latest contractions. Press OK to open Record Details for that period.
5. Seven-Day Trend shows daily counts, average daily counts, days with entries, and the average event duration for each type. Press Up or Down to select a date or hold either button to move by a week. Press OK for the selected day's hourly distribution and duration statistics. On that chart, use Up or Down to jump between days with entries, or press OK for details.
6. Record Details shows each event in one row with its start time, type, number within the day, and duration. Entries sort newest start time first, with the last saved entry first when times tie. Press OK at the top of the list to cycle through the type filters. Use Up and Down to select an entry, or hold either key to page. Press OK on an entry to see its start, end, and duration, and to edit its start time or delete the whole event. Editing the start shifts the end and keeps the duration. On a subpage, hold OK for about 0.5 seconds and release it to go back one page. Hold for 1.5 seconds to return home.

Completed events count toward the date, time slot, and statistics window of their start, including events that cross midnight. Duration is the difference between the start and end seconds on the same clock reference. Duration statistics include 0-second events and skip older entries without durations and automatic movement copies. Events longer than 4 hours, 33 minutes, and 2 seconds display as `4:33:03+` and are also skipped for duration statistics. Timers run between pages and while the display is off. Powering off or restarting clears unfinished timers. Manual clock changes affect subsequent event starts. Supported dates range from 2020 through 2099.

In the full-day Today's Statistics chart, dashed outlines show an hourly fetal movement reference from the current hour onward. Each outline averages manual entries in that hour over the past 14 days using dates with entries. One date contributes its count, and hours with no matching dates stay blank. Short-press Up or Down to switch between the full day and the last 60 minutes. When the full-day chart shows outlines, hold Up or Down to select a reference hour and see its count. The outlines update at the hour and at midnight.

## Experimental fetal heart monitoring

1. Hold OK on Home and select Fetal Heart Monitoring (Experimental). Follow the placement guide, set the clock if prompted, and select Start Monitoring. A 60-minute countdown starts once the microphone is ready. Each record requires a full minute of both audio and device time. Minutes with insufficient beat coverage are marked Invalid.
2. Press OK on Heart Rate Trend to open Fetal Heart Records. Larger dots mark suspected movements, and invalid minutes leave gaps. Signal Waveform shows the last eight seconds of heart-sound strength and low-frequency changes. Capture continues on these pages and while the screen is off.
3. After pausing or stopping, select Save Automatic Movements to preview suspected movements. Press OK again to copy them to Record Details with their original timestamps. Both the device and the phone show the acoustic BPM estimate in Record Details. You can edit or delete a copy while its original BPM and time stay in Heart Rate Trend. Home and the statistics charts count manual entries.
4. Heart Settings controls analysis frequency, minimum reliable beat coverage, and an optional minimum BPM for suspected movements. The defaults are two analyses per second and 10 seconds of reliable beat coverage. Select Save Settings to apply changes. Hold OK on the monitoring page to open the exit confirmation. Clearing from Heart Settings or choosing Clear and Exit clears monitor records, the waveform, and pending movements. Both actions keep manual records and confirmed copies.

The microphone can pick up the mother's heartbeat, body motion, and clothing noise. The BPM estimates and suspected movement marks are for experimentation. If movement decreases, stops, or changes from its usual pattern, contact your maternity care team immediately. [NHS guidance on fetal movements](https://www.nhs.uk/pregnancy/keeping-well/your-babys-movements/)

## Settings

Hold OK from Home and select Settings. Use Up and Down to select an item. Press OK to edit it, then press OK again to keep the draft value. You can preview the theme and brightness. Choose Save Settings to apply and save the adjustments. Hold OK while editing to revert the current item, or hold OK from the settings list to discard unsaved changes.

| Item | Editing or action |
| --- | --- |
| Clock | Edit the local time. Saving returns to Settings. |
| Theme | Switch between Light pink and Dark. The default is Light pink. |
| Recording tone | Changes by 10 percentage points from mute to 100%. The default is 70%. This setting controls saved and blocked recording sounds. |
| Display brightness | Changes by 5 percentage points from 20% to 100%. The default is 65%. |
| Recording protection | By default, blocks a short press within one minute of the last start of the same type. Holding still finishes the timer or saves a 0-second event. Select Off to start consecutive timers by short press. |
| Hourly reference | Sets a reference line for fetal movement on the full-day chart. Off by default. |
| Daily reference | Sets a reference line for fetal movement on the seven-day trend. Off by default. |
| Clear Records | Opens confirmation showing how many manual entries and confirmed copies will be deleted. |

Clear Records starts on Cancel. To clear Record Details, press Down to select Confirm Clear, then press OK. If the device loses power while clearing records, it resumes when it starts up again.

## Hourly and daily reference lines

In Settings, choose a reference value and press OK to edit. A short Up or Down press adjusts by 1. Hold either key to adjust by 10. Set a count from 1 to 999, or 0 to hide the line. The corresponding chart shows the fetal movement reference as a green line.

The lines compare the counts logged on the device. NHS guidance gives no fixed number of movements per day. If movement decreases, stops, or changes from its usual pattern, contact your maternity care team immediately. [NHS guidance on fetal movements](https://www.nhs.uk/pregnancy/keeping-well/your-babys-movements/)

## Power saving and wake

- Wi-Fi starts if the device needs the time at startup, you retry phone sync, or you open Data Management. The time-only hotspot turns off after syncing or after 60 seconds. The data management hotspot stays on until you leave that screen. Bluetooth stays off.
- After about 20 seconds of inactivity the backlight dims. After about 45 seconds the display turns off. When a hotspot is active, the backlight stays dimmed. The app pauses screen refresh and battery polling while the clock keeps running. The battery icon and percentage appear in the upper-right corner of every screen. The indicator shows `--` while the reading is unavailable and updates when a valid reading comes in.
- Press any right-side function button to return to the previous screen. The wake press only turns the display on. Once it is on, use the corresponding button to start or finish timing.
- The left button controls hardware power. Hold it for about half a second to turn the device on or about two seconds to turn it off. [Hardware specifications](docs/hardware-design/specifications.md)

## Sync time from a phone

When you turn the device back on with the hardware power button, it opens a password-free time sync hotspot. It uses the same network name each time and shows it on the device screen.

1. Join the hotspot in your phone's Wi-Fi settings the first time and leave auto-join enabled if available. Your phone decides when to reconnect and open the sign-in page.
2. Opening the sign-in page automatically sends the phone's current local date and time. The device closes the hotspot and returns to the home screen after syncing. If the page does not open, stay connected and visit `http://192.168.4.1` in your browser.
3. If the hotspot times out, hold Up on the home screen to retry. You can also press OK to set the time manually.

## Manage records from a phone

1. Hold OK on Home, select Data Management and press OK. On your phone, join the Wi-Fi hotspot shown on the device. It accepts one connection at a time without a password.
2. Open the sign-in page or visit `http://192.168.4.1` in the phone's browser. If prompted, stay connected to the hotspot. The page also syncs the clock when the device needs the time.
3. Record Details shows one row per event with its start, end, and duration. You can filter by date or type, page through results, edit start times, and delete individual events. The filtered results display the timed event count, average, shortest, longest, and total duration per type.
4. Switch to Import and Export on the web page. Download Backup saves both journals and preserves types, durations, and older Strong marks. Export to Fetal Movement Tracker carries the start times of manual fetal movements, existing confirmed copies, and original heart monitoring to newer TD releases that support split backups. Use Yunji's full backup to keep durations and contractions. TD v0.8 has a separate heart backup option. To import, choose a `.tdbak` file and select Check Backup. Review the entries and confirmation updates, then confirm or cancel on the web page.
5. You can continue using the page after each operation. Hold OK on the device for about 0.5 seconds and release it to close the hotspot and return to the menu. Hold for 1.5 seconds to go straight home. Leaving before confirming an import cancels it.

To migrate from Fetal Movement Tracker (`passport-td`), download its `.tdbak` file from the backup page, then select it in Yunji's Import and Export panel. Manual fetal movements go into Record Details and the original heartbeat records appear in Heartbeat Trend. When importing a TD-compatible backup, Yunji matches manual fetal movements one for one within the same second and keeps the durations already on the device. Yunji also reads its own older backups. Journals and full backups containing timed events require a version of Yunji with timing support. A confirmed movement in an older mixed backup restores both the original monitor record and its copy if the original is present. Imports commit both journals together and retain confirmations from either side. After an interruption, startup recovers either the original journals or the completed import. The device reports when an import would exceed 4,096 entries in either journal. Files transfer directly through the device hotspot.

## Local records

Record Details and heart monitoring each hold 4,096 entries. New measurements replace the oldest monitoring record at capacity. Manual entries replace the oldest detail at capacity. Copying confirmed movements reports insufficient space if they cannot fit in details. The `movement` NVS partition (320 KiB starting at `0x7b0000`) holds details and settings. The new partition table reserves `heart_data` for heart monitoring and `td_staging` for importing backups in chunks. Upgrades keep reading existing monitoring journals and split older mixed journals into their respective stores. Confirm the clock again after a complete power loss. A full-chip erase clears both journals.

## Build and flash

The target is a FoloToy AI Passport with an ESP32-C3 and 8 MB of flash. Install and activate ESP-IDF 5.5.3, then build from the main branch. [ESP-IDF setup guide](docs/development/engineering/environment-setup.md)

Complete firmware images and release notes will be available on GitHub as versions are released. [Firmware releases](https://github.com/Lydanne/passport-yd/releases)

```sh
git clone https://github.com/Lydanne/passport-yd.git
cd passport-yd
./tools/validate.sh
```

- **First installation or a complete refresh.** Write the verified merged `build/FoloToy-AI-Passport-full.bin` to `0x0`. The write range can overwrite the previous firmware's default NVS settings.
- **Upgrade while keeping existing records.** Download a full backup and check that the installed bootloader and partition layout are compatible. If compatible, use the same build's `flash_args` to write only `FoloToy-AI-Passport.bin` at `0x10000`. Backups still use device memory to import on the old partition table. To switch back to Fetal Movement Tracker, export a compatible backup first and import it through that app's web page. Replacing only the application can leave the older firmware unable to read Yunji's journal. [Flashing and stored data](docs/development/engineering/firmware-layout.md#flashing-and-stored-data)

## Device checks

- After setting the clock, use Up and Down to start and finish both timers. Check the counts and event details. With recording protection enabled, verify that a short press is blocked during the same-type countdown and holding still finishes the timer or saves a 0-second event. Verify that the first press with the display off only wakes it.
- Open Today's Statistics and switch between the full day and the last 60 minutes. Check both chart series, the fetal movement peak, contraction intervals, and average durations. Record an event across midnight and check its start-day attribution and end time. Press OK for details and test filtering, pagination, and the return path.
- Open Seven-Day Trend, select dates and move by a week. Check the selected day's counts, hourly chart, and details. Check Chinese labels, the battery, time, and page number in both themes.
- Change brightness and recording tone. Test saving and leaving without saving, then restart to verify the values. Check clock editing and the clear confirmation screen in Settings.
- Check date and type filters, pagination, and duration statistics on the phone. Export a full backup, leave Data Management, undo the latest entry, then open the page again and check the backup. Test cancelling and confirming the import. Verify the restored numbering, type, and duration, reimport the same backup to check duplicate handling, and import a legacy fetal movement backup.
- Verify that the hotspot stays connected after both import and export, still accepts transfers after two minutes, and turns off when you leave Data Management. Check phone clock sync and current draw with the screen on, dimmed and off.
- Check microphone warm-up, minute records, tones, capture with the screen off, pause and resume, the trend, and the waveform. Confirm that saved suspected movements show a BPM in both device and phone details. Edit the copy's time and delete it, then check that its original time and BPM stay in the trend. Test both monitoring clear actions, full backups, and the TD-compatible export.
- Check the full-day chart with one, two, and zero matching dates. Switch to the last 60 minutes and back, then verify that the outlines update at midnight.
