[简体中文](README.md) · **English**

# passport-yd

## Yundong (孕动)

By [lydanne](https://github.com/lydanne) · [Application source](https://github.com/Lydanne/passport-yd)

Yundong is an offline tracker for FoloToy AI Passport. The current baseline records, analyzes, and backs up fetal movement entries. The next development step adds contraction timing, history, and statistics. [Baseline source · Fetal Movement Tracker v0.5.2](https://github.com/Lydanne/passport-td/tree/v0.5.2-passport-td)

The current fetal movement screens use the device's 240×320 display and three function buttons. A short press of OK on the home screen records a movement with a timestamp to the second. The device stores entries in its own flash and can send a backup directly to a phone or computer through a temporary hotspot.

![Fetal Movement Tracker screens for the home page, today's analysis, seven-day trend, hourly distribution and entry details](docs/assets/fetal-movement-preview.png)

_The recordings and reference counts in the preview are examples._

### Recording and statistics

1. When the home screen asks you to set the time, hold Up to [sync from a phone](#sync-time-from-a-phone) or press OK to set it manually. Use Up and Down to select a date or time field and press OK to edit it. Adjust with Up and Down, then press OK to confirm. Select Save Time and press OK at the start of the minute. You can still view existing records.
2. Press OK on the home screen to record a movement. Today's count updates, and a confirmation appears beside the latest timestamp. The speaker plays a short tone if sound is on. Recording protection is on by default, so Home shows how many seconds remain before you can record again. Pressing OK during that countdown leaves the count as it was and plays two short descending notes if sound is on. Home also shows yesterday's count and the count for the past 60 minutes.
3. Press Down from home for today's analysis. It shows today's total count, 24-hour distribution, peak hour, and first and last timestamps. Press OK to see today's entries and use Up and Down to page through them. The device needs a set clock to identify today's date.
4. Press Up from home for the seven-day trend. It shows counts per day, the total, the average across seven calendar days, and the number of days with records. Press Up to select the previous date or Down to select the next date. Hold either key to move by seven days. The chart highlights the selected date. Press OK to see its hourly distribution.
5. In the hourly distribution, use Up and Down to jump between dates with records. If peak hours tie, the chart shows the earliest one. Press OK for the entries on the displayed date in reverse order of entry. On a subpage, hold OK for about 0.5 seconds and release it to go back one page. Keep holding it for 1.5 seconds to go directly home.
6. Hold OK on home to open the options menu with its first item, Undo Latest Entry, selected. Press OK to see the entry's timestamp, then press OK again to confirm. Hold OK for about 0.5 seconds and release it to cancel and return to the menu. The menu also offers clock calibration, export and import, and Settings.

The past-60-minute count can cross midnight. Clock adjustments affect subsequent entries. Supported dates range from 2020 through 2099.

While editing the clock, hold OK for about 0.5 seconds and release it to discard the current field's edit. Use the same gesture from the list to leave clock setup. Hold OK for 1.5 seconds to return home.

### Settings

Hold OK on the home screen to open the options menu, then select Settings. **Use Up and Down to select an item. Press OK to enter editing, adjust with Up and Down, then press OK again to confirm and return to the list.** Press OK on Save Settings or Clear Records to run that action.

| Item | Editing or action |
| --- | --- |
| Theme | Up and Down switch between Light pink and Dark with an immediate preview. The default is Light pink. |
| Recording tone | Up raises and Down lowers volume in 10-percentage-point steps from mute to 100%. The default is 70%. This setting controls both saved and blocked recording sounds. |
| Display brightness | Up raises and Down lowers brightness in 5-percentage-point steps from 20% to 100%. The default is 65%. Changes preview immediately. |
| Recording protection | Up and Down switch between 1 minute and Off. The default is 1 minute. Select Off to save consecutive entries. |
| Hourly reference | Sets the reference count for each clock hour in the hourly distribution. Off by default. |
| Daily reference | Sets the reference count for the daily total. Off by default. |
| Save Settings | Saves your edits and returns to the options menu with a confirmation message. |
| Clear Records | Opens a confirmation screen showing how many entries will be deleted. If there are no entries, the device shows a message. |

Saved settings stay on the device across power cycles. While editing an item, hold OK for about 0.5 seconds and release it to discard that item's edit and return to the list. From the list, the same gesture discards unsaved edits and returns to the options menu. Hold OK for 1.5 seconds to discard unsaved edits and go directly home.

The clear confirmation screen starts on Cancel. Press OK on Cancel to return to Settings. To delete all local movement records, press Down to select Confirm Clear, then press OK. Deletion is permanent. If the device loses power while clearing records, it resumes when it starts up again.

![Options menu, settings list, daily reference editor, and clear records confirmation screen](docs/assets/fetal-movement-settings.png)

### Hourly and daily reference lines

In Settings, select Hourly Reference or Daily Reference and press OK to edit. Press Up or Down to adjust by 1, or hold either key to adjust by 10. Enter a count from 1 to 999, or set it to 0 to hide that guide. Press OK to confirm, then select Save Settings.

Today's analysis and historical hourly distributions show the hourly reference as a green line across the hourly chart. A green marker below the daily total shows the daily reference. The seven-day trend draws a green line at the daily reference across its bars. The current settings apply to both today's and historical dates.

The lines compare the counts logged on the device. NHS guidance gives no fixed number of movements per day. If movement decreases, stops, or changes from its usual pattern, contact your maternity care team immediately. [NHS guidance on fetal movements](https://www.nhs.uk/pregnancy/keeping-well/your-babys-movements/)

### Next-hour reference

Today's analysis shows a reference for the next whole hour. At 14:35, for example, it shows 15:00–16:00. The device calculates the mean locally over the preceding 14 days, using dates that have entries during that hour. It shows a mean once at least three dates match. From 23:00 onward, the page shows the records already entered that day.

### Power saving and wake

- Wi-Fi starts briefly if the device needs the time at startup, you retry phone sync, or you open backup. The time-only hotspot turns off after syncing or after 60 seconds. The backup hotspot turns off after a file transfer or after two minutes. Hold OK for about 0.5 seconds and release it to close either hotspot. Holding for 1.5 seconds closes it and takes you home. Bluetooth stays off.
- After about 20 seconds of inactivity the backlight dims. After about 45 seconds the display turns off. The app pauses screen refresh and battery polling while the clock keeps running. The battery icon and percentage appear in the upper-right corner of every screen. The indicator shows `--` while the reading is unavailable and updates when a valid reading comes in.
- Press any right-side function button to return to the previous screen. The wake press only turns the display on. Once the screen is on, press OK again to record a movement.
- The left button controls hardware power. Hold it for about half a second to turn the device on or about two seconds to turn it off. [Hardware specifications](docs/hardware-design/specifications.md)

### Sync time from a phone

When you turn the device back on with the hardware power button, it opens a password-free time sync hotspot. It uses the same network name each time and shows it on the device screen.

1. Join the hotspot in your phone's Wi-Fi settings the first time and leave auto-join enabled if available. Your phone decides when to reconnect and open the sign-in page.
2. Opening the sign-in page automatically sends the phone's current local date and time. The device closes the hotspot and returns to the home screen after syncing. If the page does not open, stay connected and visit `http://192.168.4.1` in your browser.
3. If the hotspot times out, hold Up on the home screen to retry. You can also press OK to set the time manually.

### Export and import

1. Hold OK on the home screen to open the options menu. Use Up or Down to select Export and import, then press OK to start the temporary Wi-Fi hotspot. The screen shows the network name. Nearby devices can join without a password while the hotspot is on. One device can connect at a time.
2. Connect a phone or computer to the hotspot and use the sign-in page, or visit `http://192.168.4.1` in a browser. If your phone reports that the hotspot has no Internet access, choose to stay connected. This page also syncs the time if the Passport needs it.
3. To export, select the download link and save the `.tdbak` file. It contains all records currently saved on the device and their timestamps.
4. To import, select a previously exported `.tdbak` file and send it. The hotspot turns off after the file arrives, and the device shows how many entries it can add. Press OK on the device to confirm, or hold it for about 0.5 seconds and release it to cancel.

Import keeps existing entries. For a timestamp appearing in both the device and the backup, it keeps the larger occurrence count. Reimporting the same backup therefore leaves the count unchanged. The device reports when the combined total would exceed 4,096 entries. Files transfer directly through the device hotspot. Keep downloaded backups in a private location.

### Local records

The device keeps up to 4,096 entries. When full, each new entry replaces the earliest one still stored. A saved entry survives power-off and battery depletion. Confirm the clock again after a complete power loss. Records live in a dedicated, unencrypted `movement` NVS partition (320 KiB starting at `0x7b0000`). A full-chip erase clears them.

### Build and flash

The target is a FoloToy AI Passport with an ESP32-C3 and 8 MB of flash. Install and activate ESP-IDF 5.5.3, then build from the main branch. [ESP-IDF setup guide](docs/development/engineering/environment-setup.md)

Complete firmware images and release notes will be available on GitHub as versions are released. [Firmware releases](https://github.com/Lydanne/passport-yd/releases)

```sh
git clone https://github.com/Lydanne/passport-yd.git
cd passport-yd
./tools/validate.sh
```

- **First installation or a complete refresh.** Write the verified merged `build/FoloToy-AI-Passport-full.bin` to `0x0`. The write range can overwrite the previous firmware's default NVS settings.
- **Upgrade while keeping existing records.** Check that the installed bootloader and partition layout are compatible. Use the offset shown in the same build's `flash_args` to write only `FoloToy-AI-Passport.bin` at `0x10000`. Records and settings reside in the `movement` data partition at `0x7b0000`. [Flashing and stored data](docs/development/engineering/firmware-layout.md#flashing-and-stored-data)

### Device checks

Check the Chinese labels and charts. With recording protection off, add three entries and undo one. Listen for one tone after each successful save and silence when undoing an entry. Turn the device off and back on. History should show two more entries for that date than before the test. Set the clock again and wait about 45 seconds for the screen to turn off. The first OK press should only wake the display. The next should add an entry and play a tone. Use a current meter to compare power draw with the display on, dimmed and off.

Press Down from home for today's analysis. Press OK to check the entries and totals for today, then hold OK for about 0.5 seconds and release it to return to today's analysis. From home, press Up and choose an older date with records in the seven-day trend. Press OK twice to see its hourly distribution and entries. Verify that the selection stays on the same date when going back one page at a time. Keep holding OK from the details page for 1.5 seconds and check that it takes you directly home. Check that the next-hour reference appears only in today's analysis and disappears at 23:00.

In Settings, choose an item with Up and Down. Press OK to enter editing, adjust the item with Up and Down, and check the live theme and brightness previews. Press OK again to return to the list. Test holding OK to cancel an edit, saving, and recovery after reboot. With recording protection on, save an entry on home and press OK again. Check for the protection message and the blocked tone, and verify that the count stays as it was. Set the volume to mute and check that both tones are silent. Verify you can save again at 60 seconds. Turn protection off and check consecutive saves.

Set and save both reference counts, then check the guides in today's analysis, a historical hourly distribution, and the seven-day trend. Restart to check that both values are saved. Set each to 0 and check that its guide disappears. Check battery icon and percentage alignment across pages in both themes.

Open manual clock setup and check that Up and Down move the selection. Press OK to edit the selected date or time field and adjust it with Up and Down. Check confirmation, holding OK to cancel, and Save Time.

Use test entries to check the clear flow. Choose Cancel first and verify that the entries remain, then confirm deletion. Restart and check that history is empty, the saved settings load, and you can add a new entry.

Open Export and import from the options menu and download a backup. Undo its latest entry, then import and confirm the backup on the device. Verify that the entry was recovered. Import the same backup again and check the count. Test uploading a damaged file, cancelling confirmation, and waiting two minutes. Check that the hotspot disappears after completion or exit. Leaving the backup screen should return to the options menu.

Unplug USB and use the left power button to turn the device off and back on. Verify that the hotspot name stays the same, then test reconnecting, the sign-in page, automatic time sync and hotspot shutdown with a phone. Turn off Wi-Fi on the phone and restart the device again. Verify that the hotspot closes after 60 seconds and that you can retry or set the time manually from the home screen.
