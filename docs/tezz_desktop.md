# TEZZOS desktop and hardware integration

## Laptop retest

### Latitude 5480 input and desktop

For 0.1.25 use the freshly built 52 MiB `tezzos-usb.img`. Its dedicated TEZZFS partition can persist Notes and Settings. Check `lsblk` after normal boot for the active volume and generation. The published [single-partition USB image](https://tezznative.org/download/tezzos/0.1.22/tezzos-usb.img) is the earlier 0.1.22 build. The UEFI loader contains the same TEZZ KERNAL as the ISO. It does not need to open a separate kernel file on the USB. It prefers the console display, preserves compatible panel modes and tries lower resolutions in recovery. The 0.1.22 images are unsigned.

### Android USB tethering

On 0.1.14 the Latitude detected the POCO F7 as `2717:FF40` on port 2. The phone was configured for media and no network interface was active. The timeout counter is cumulative across devices. The driver checks up to eight configurations on a media phone for an advertised network interface. A manual `usb rescan` also retries a parked media phone when the controller missed a mode change.

1. Choose **1** at boot and leave the boot drive connected. Unlock the POCO F7, enable mobile data and use the same data cable and direct USB port that worked under Windows. Press **F1** and run `usb` before and after attaching the phone. Compare the port number and VID/PID.
2. Look for **phone/media configured** or an active USB network interface. Android can present a media configuration before switching to tethering. TEZZOS selects that configuration without opening files or starting a debugging session. Run `net tether` first. Enable **USB tethering** on the phone within 30 seconds. TEZZOS waits for the new interface while keeping the desktop responsive.
3. Wait for the phone to reconnect. Run `usb` again. Look for **USB RNDIS active** or **USB NCM active** with a first counter of 1. If the wait expired, run `net tether` again. Run `net` to check the DHCP lease, gateway and DNS. Use `net off` to disconnect.
4. If Android still greys out tethering, run `usb rescan`, reconnect the phone and compare `usb` again. Stage 2 means the host failed to allocate a slot before it could read the device ID. A zero ID alone cannot identify the phone. A quarantined slot has no confirmed release. Check **Command recoveries** and the timeout count. Stages 12 and 13 report media configuration success and failure respectively. Stages 14 and 15 indicate failed NCM and RNDIS negotiation.

If the POCO switch turns itself off, run `usb` before unplugging. **Last USB network** records the last network interface attempted even if the phone has returned to media mode. Match the port and VID/PID. A previously attached device may have left this record. Probe 8 means enumeration succeeded. RNDIS stages 1 through 5 indicate initialization, permanent MAC query, current MAC fallback, packet filter and completion respectively. Response `FFFFFFFF` means no matching response was recorded. The host consumes [RNDIS notifications](https://github.com/torvalds/linux/blob/v6.12/drivers/net/usb/rndis_host.c) during negotiation. Seeing only media mode on a fresh boot means the host has yet to recognize a tether interface.

One directly attached USB network device is supported. External hubs and iPhone tethering are outside this driver. CDC NCM uses 16-bit transfer blocks without CRC. The controller tests exercise media-to-network transitions, timeout recovery and data transfer. On the Latitude 5480, the POCO F7 switched to `2717:FF80`, reached RNDIS stage 5 and obtained a DHCP lease with the USB mouse active. See [Android USB configuration](https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/services/usb/java/com/android/server/usb/UsbDeviceManager.java), [NCM gadget handling](https://github.com/torvalds/linux/blob/v6.12/drivers/usb/gadget/function/f_ncm.c) and [xHCI command recovery](https://github.com/torvalds/linux/blob/v6.12/drivers/usb/host/xhci-ring.c).

Use `python scratch/test_tether_vm.py build/tezzos.iso --out build/phone` and repeat with `--ethernet` in another output directory. QEMU verifies RNDIS removal and reattachment, manual stop and start, DHCP, local HTTP and Ethernet fallback. That test cannot establish mobile internet access on the phone.

### Clock and battery

Click the taskbar time or battery, or press **F2**. Click Clock to switch between 24 hours and AM/PM. Both display seconds. Region cycles through ISO, United States, United Kingdom and India date formats. Adjust the display in 15-minute increments relative to the machine clock. The center button resets the offset. Region does not apply a time zone or daylight saving rules. The hardware clock stays unchanged. Settings reads older TZ1 records and writes TZ2 on mounted TEZZFS storage. RAM-only preferences last for the session.

Power information uses optional [EFI battery status](https://learn.microsoft.com/en-us/windows-hardware/drivers/bringup/efi-battery-charging-protocol) at startup and bounded Smart Battery reads on selected enabled [Intel SMBus controllers](https://github.com/torvalds/linux/blob/v6.12/drivers/i2c/busses/i2c-i801.c). Smart Battery polling runs at 30-second intervals. Dell EC readings refresh every 15 seconds after a successful sample. **At boot** identifies a snapshot. **N/A** means no supported reading.

Run `battery` in Terminal for ACPI table and battery counts, SMBIOS design capacity when available, and charge source. UEFI startup checks [ACPI battery objects](https://uefi.org/specs/ACPI/6.6/10_Power_Source_and_Power_Meter_Devices.html) in the DSDT and SSDTs. Only constant status and information packages can supply an ACPI charge snapshot. Systems with dynamic embedded-controller methods can show **BAT --**. Design capacity alone gives no charge estimate. QEMU fixtures supplied a 37% ACPI snapshot and a separate 42,000 mWh SMBIOS inventory record with unknown charge.

On matching Latitude firmware, TEZZOS checks seven features of the [Dell ACPI table](https://github.com/linuxhw/ACPI/blob/master/Notebook/Dell/Latitude/Latitude%205480/3A39526FD3E9#L39497) before accessing the controller. A full match gives layout mask `7F`. On 0.1.18 the Latitude reported retry code `-6` at slot 1 with input buffer full (status 2). The presence check and all three selector writes shared a single deadline. The [controller write](https://uefi.org/specs/ACPI/6.6/12_Embedded_Controller_Interface_Specification.html#write-embedded-controller-wr-ec-0x81) now waits separately after the command, address and value, with limits of 10, 10 and 20 ms based on the PIT calibration. Only a primary-only presence reading permits writing 1 to EC03 under the ACPI global lock. No charger settings change.

Retry code `-6` means selection was deferred before the write. Codes `-7`, `-8` and `-9` distinguish a timeout after the command, address or value, respectively.

The percentage uses remaining capacity divided by the last full capacity. The driver checks repeated readings, voltage and consistency with the SMBIOS design energy. If the charge stays unknown, run `battery` again after 30 seconds and record the retry code, sample slot and any raw values. Code `-11` at slot 16 now indicates inconsistent full-capacity samples.

### 0.1.22 network retest

The Latitude 5480 on 0.1.20 collected 17 calibration records, read 38 channels and found six networks. The driver stopped on Intel notification `0xC9` during stage 20. It displayed results after releasing the radio, so the listed networks could no longer be selected. The [scan service](../lib/iwl_service.tn) now queues a region update until the passive scan finishes. A later update pauses selection while the [station](../drivers/wifi.c) requests the new profile. Each reply is checked against board and radio limits. See the [Intel notification format](https://codebrowser.dev/linux/linux/drivers/net/wireless/intel/iwlwifi/fw/api/nvm-reg.h.html#405) and [iwlwifi handling](https://codebrowser.dev/linux/linux/drivers/net/wireless/intel/iwlwifi/mvm/nvm.c.html#591).

The Latitude froze when the old Connect button was pressed without a
network cable. Both the pointer and the blue activity dot stopped until
reboot. That button started the I219 Ethernet controller. Wi-Fi now has a
separate card. Opening the panel leaves hardware unchanged. Selecting Wi-Fi starts discovery on an idle Intel 8265.

To get online over Ethernet in normal desktop mode, plug the Ethernet
cable into a router that offers DHCP, press **F1**, then run `net connect`.
The command queues the same wired request as the network panel. Run
`net` to check IPv4, gateway and DNS. Repeating the command keeps an
active lease. Use `net off` to disconnect. The Intel I219-LM still needs a
physical test. An IPv4 address alone does not prove internet access.

1. Choose **1** at the UEFI startup menu. Leave Ethernet unplugged and the
   boot drive connected. Use the built-in keyboard and trackpad.
2. Press **F6** and click **Wi-Fi**. Check that Ethernet stays off and
   the pointer moves during discovery. Follow the [connection steps](#intel-8265-discovery).
   **Esc** goes back one view. **F6** closes the popup.
3. Type in Notes, then press **F1** and run `version`, `net`, and `wifi`.
   Optional `wifi check` reads the Intel 8265 revision and radio control
   registers only if the device is powered, mapped and matches the driver.
   Record the output or the reported reason for skipping the check.
   Type a few letters without pressing Enter. The caret should follow
   the input and blink every 500 ms while idle. Check the lower halves
   of letters such as g and p, then press Backspace to erase them.
   To run the experimental PCI preparation, follow the steps below.
4. For a separate wired test, select **Enable Ethernet** with **F6**, **Tab**,
   **Enter**. With no cable the I219 should report no wired link without
   a reset. Try plugging in a cable and check `net` for an IPv4 lease.
   If input stops, record the last visible status and whether the dot stopped.
   Use **2** at boot for the offline desktop.

Ethernet startup now advances one stage per desktop turn after presenting
the frame. The I219 waits for link before attempting NIC ownership, drains
pending transfers, then allows at least 20 ms after reset before any device
readback. See the [Intel Ethernet reset sequence](https://codebrowser.dev/linux/linux/drivers/net/ethernet/intel/e1000e/ich8lan.c.html#4895).
A firmware-disabled PHY may never report link. A single stalled hardware
access can still block this cooperative loop. The physical cause is unconfirmed.

The 8265 API 36 parser checks both CPU maps and separates paging data from
direct transfers. It can enumerate 158 runtime and 169 initialization blocks
of at most 4 KiB each. The [Intel CSR definitions](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/intel/iwlwifi/iwl-csr.h)
describe the clock and radio switch status bits. The `wifi check` diagnostic is read-only. The separate `wifi init` command
tests the initialization image. Use the desktop or Terminal to scan and join.

The [wired mouse issue with the boot drive attached](usb_mouse_latitude_5480.md)
is deferred. Use the built-in input devices for this network test.

### Intel 8265 preparation on the Latitude 5480

The 0.1.9 laptop report shows device `8086:24FD`, subsystem `8086:0050`,
revision `78`, a recognized firmware image and PCI memory decoding off.
The firmware file is on the boot image. The adapter is not running it.

In normal mode open Terminal and run `wifi prepare`. Wait one second,
then run `wifi`. Record the PCI command, BAR0, last CSR values if present
and the status line. Run `wifi off` to release the device. The **F6** panel now offers a complete scan request instead of a preparation shortcut. Leave Ethernet off
during this test. No password is needed. Never enter one in Terminal.

| Status | Meaning |
| --- | --- |
| PCI memory off | The firmware left access disabled. Preparation requests access. |
| No assigned Wi-Fi memory window | The driver cannot use the supplied address. No replacement address is guessed. |
| Wi-Fi ownership timed out | The controller did not accept the ownership request. |
| Wi-Fi MAC clock timed out | The clock did not become ready within the wait period. |
| Wireless radio blocked by hardware | The hardware switch status indicates a block. |
| MAC ready / firmware not running | Clock initialization passed. No network scan or connection has taken place. |

The [preparation sequence](../lib/iwl8265.tn) checks the PCI identity,
power capability and address before accessing registers. It leaves bus
mastering disabled and advances after desktop presentation. A timeout or
cancellation attempts to release only resources acquired by this request.
For the controller clock and ownership semantics see Intel's [PCIe transport](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/intel/iwlwifi/pcie/trans.c#L537)
and [clock initialization](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/intel/iwlwifi/iwl-io.c#L419).
Run `scratch/test_wifi.ps1` on Windows to exercise the TezzNative state
machine with simulated registers. This does not exercise physical hardware.

### Intel 8265 initialization test

The Latitude 5480 report for 0.1.10 showed PCI command `0002`, BAR0
`EF000004`, controller revision `0230` and control `08040005`.
This confirms MAC clock readiness. Repeating `wifi prepare` now preserves
the existing request and reports its state.

1. Boot option **1**, press **F1** and run `wifi prepare`. Wait a second and run `wifi`.
2. If the result is **MAC ready / firmware not running**, run `wifi init`.
   This is an experimental hardware test. Save work first. A physical
   controller stall could require a reboot.
3. Wait five seconds and run `wifi`. Record the block count, IRQ, FH and
   final message. `wifi off` requests cancellation during the test. On
   completion the driver stops the controller and retains the result.
4. **INIT ALIVE received / test complete** means the adapter returned a
   successful firmware startup notification. No network connection follows.
   A timeout, rejected image or hardware error is a failed test. If the
   result requests a reboot, restart before attempting another test.

On the Latitude 5480, the 0.1.13 test sent 169 INIT blocks. The CPU, Load and RX reads returned `0xA5A5A5A2` and ALIVE timed out. That repeated value indicates an invalid bus read. Version 0.1.14 keeps MAC access requested through the wait, checks each section marker and retains the last valid snapshot on a bus timeout. It uses polling with the PCI interrupt line masked and declines inherited MSI or MSI-X delivery. Record the final status, IRQ, FH, CPU, Load, RX and Closed fields before starting a new test. A successful ALIVE reply only verifies initialization firmware startup. Use the separate discovery command for runtime testing.

In 0.1.11 the Latitude returned "Wi-Fi controller in reset" before the
first transfer. That message used a common mask for three different
[CSR_RESET bits](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/intel/iwlwifi/iwl-csr.h#L228-L233).
The photo does not identify which bits were set. Record the new
`CSR_RESET before` and `last` readings with the block count. A stopped
master triggers one software reset with PCI bus mastering disabled.
An existing software reset gets time to settle. The driver checks
ownership, MAC clock and hardware radio state again before setting up
the receive ring. A stuck command or unreadable register stops startup.

Only the reported Intel subsystem `8086:0050` with PCI revision `78` and
controller revision `0230` can run the test. The [TezzNative transport](../lib/iwl_boot.tn)
allocates a 32-entry receive ring and transfers one block per service turn
using channel 9. It polls for transfer completion and checks the returned
ALIVE packet. It keeps the DMA pages reserved if shutdown cannot be confirmed.
Neither opening the network panel nor preparing the clock starts this transfer.
The [Intel PCIe driver](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/intel/iwlwifi/pcie/trans.c#L658),
[flow handler registers](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/intel/iwlwifi/iwl-fh.h)
and [ALIVE format](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/intel/iwlwifi/fw/api/alive.h)
document the hardware interface. The 0.1.14 Latitude test returned a real INIT ALIVE after 169 blocks,
with status `0xCAFE`, LMAC 36, UMAC 25 and scheduler `0x00817080`.
The test shuts down the device after the reply.

### Intel 8265 discovery

Choose normal startup. Press **F6** and click **Wi-Fi**. Discovery starts automatically on an idle adapter. Use **Stop** to cancel or **Scan** to retry.

The [service](../lib/iwl_service.tn) follows the [INIT and runtime sequence](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/intel/iwlwifi/mvm/fw.c). It sends one command at a time. Record the final status, stage, TX, RX, calibration count and channel count. If TX is `0x0188`, include the NVM lines showing the requested section, request size, reply bytes, status, type, offset and length. A short reply may lack a complete header.

The [NVM read](https://github.com/torvalds/linux/blob/v6.6/drivers/net/wireless/intel/iwlwifi/mvm/nvm.c#L67-L135) uses the outstanding request to identify a section when the firmware returns a zero type. A conflicting section ID in the low byte, a bad offset or a truncated payload stops discovery. If the first 2 KiB regulatory read returns an invalid address, the service retries once for the channel table alone. Channels must be valid in the [board data](https://github.com/torvalds/linux/blob/v6.6/drivers/net/wireless/intel/iwlwifi/iwl-nvm-parse.c#L46-L89) and belong to a supported band. When location-aware regulation is enabled or its setting is unavailable, the [current firmware profile](https://github.com/torvalds/linux/blob/v6.6/drivers/net/wireless/intel/iwlwifi/mvm/mac80211.c#L168-L175) must also permit each channel.

| Stage | Operation |
|---|---|
| 1, 8 | INIT paging and NVM version |
| 2, 9 | Channel permissions and location-aware regulatory settings |
| 6, 7 | Optional MAC override, supported bands and antenna masks |
| 3, 4 | Enable antennas and collect calibration data |
| 10–14 | Runtime paging, antenna selection, calibration replay and radio configuration |
| 15–17 | Configure command queues and auxiliary station |
| 22 | Check the current firmware channel profile when required |
| 18, 23, 24 | Configure PHY contexts, thermal monitoring and device power |
| 19, 20 | [Passive scan](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/intel/iwlwifi/fw/api/scan.h) configuration and request |
| 21, 25 | Wait for completion and apply pending region changes before enabling selection |

Test in normal mode with a nearby open, WPA2 Personal or WPA3 Personal (AES-CCMP) test network. Use a temporary test password. The station implementation is experimental.

1. Select the network within three minutes of scan completion. Use **Next** or **Prev** for additional results. The wheel, arrow keys, Page Up, Page Down and Enter also work. **Limited** means the Intel profile disallows transmitting on this channel. **Other** means the advertisement cannot be used for a supported association. Select the row for guidance.
2. Enter 8 to 63 printable ASCII characters for WPA2 Personal or 1 to 63 for WPA3 Personal in the masked field. Click **Connect** or press **Enter**. **Back** or **Esc** clears the entry. An open network requires confirmation without a password.
3. Wait for **Connected** and an IPv4 address. Select **Disconnect** to release the radio. If the connection fails, record the message and the outputs of `wifi` and `net` without including any password.

For a Terminal test, use `wifi scan`, wait for `wifi` to show selectable results, then run `wifi join N` with the listed number. Type a password only at the hidden prompt. Run `wifi off` to disconnect.

When the Intel adapter replies to a reservation request, the [station](../drivers/wifi.c) waits for a [start notification](https://codebrowser.dev/linux/linux/drivers/net/wireless/intel/iwlwifi/fw/api/time-event.h.html#238) for the same event and MAC context. A missing or refused start triggers a bounded retry. Include the `Channel attempt` line from `wifi` when reporting a failure.

The driver uses a single 20 MHz channel. WPA3 Personal uses [SAE](../drivers/wifi_sae.h) group 19 with hunting and pecking or hash-to-element, CCMP-128 and protected management frames with BIP-CMAC-128. When a network offers both PSK and SAE, TEZZOS chooses SAE and does not fall back after a failed handshake. The implementation is experimental and has not had an independent security review. Hidden networks, enterprise authentication, WPA2 with mandatory management protection, other SAE groups, password identifiers, roaming, pairwise key rotation and saved profiles are unsupported. A channel change or link loss may require another scan and join.

In 0.1.23, a beacon picked up on an overlapping channel is assigned to the advertised primary channel if the current scan profile allows it. A direct observation takes priority. If the POCO F7 still shows **Limited** on channel 12, try a permitted channel such as 1, 6 or 11 if the phone exposes that setting. The driver continues to enforce the board and firmware channel restrictions.

After joining, leave the link idle for at least a minute. Check `wifi` and `net` again and load a page. The driver probes after eight seconds without an acknowledged transmission. It requires both reception and acknowledgements to be absent for over 30 seconds before declaring an idle link lost. The `wifi` report counts probes and authenticated group-key renewals. A zero renewal count is normal until the AP rotates its keys. If the AP explicitly disconnects the station, record the reason code before scanning again.

`scratch/test_iwl_transport.ps1` and `scratch/test_iwl_scan.tn` cover simulated calibration, region changes, scan and beacon handling. `python scratch/test_wifi_station.py --dhcp` uses a simulated access point for channel reservations, open association, WPA2 and WPA3 handshakes, protected management frames, encrypted DHCP, replay rejection and link loss. The new idle and key-renewal behavior needs a Latitude retest. QEMU has no 8265 radio in this suite.

### SSH diagnostics

Use a trusted local network with both computers on the same IPv4 subnet. Keep TCP port 2222 off the public internet. This experimental service runs in the kernel and has not been independently reviewed. It is disabled at boot.

1. On TEZZOS, connect in **F6 > Wi-Fi** and run `net` in Terminal. Check that you have an IPv4 address. Run `ssh on` and leave the **Host SHA256** fingerprint visible.
2. On a second computer with Python 3, OpenSSH and `ssh-keygen`, open the TEZZ-OS source directory. Run `python tools/tezz_ssh.py 192.168.1.18 report` using the current address from `net`. Omit `report` for an interactive diagnostic prompt. The [helper](../tools/tezz_ssh.py) prints its temporary client fingerprint.
3. Compare the host fingerprint in the OpenSSH prompt with **Host SHA256** on TEZZOS. Accept only an exact match. While the client waits, run `ssh` locally on TEZZOS. Compare **Pending SHA256** with the client fingerprint printed in step 2. If the full values match, type `ssh allow` on TEZZOS within 90 seconds. On any mismatch run `ssh off`.
4. Review the report before sharing it. It can include IP addresses, SSIDs, MAC addresses and device identifiers. Keep private keys and passwords on their original device.
5. Use `exit` to end an interactive session and `ssh off` locally to revoke access. The helper removes its temporary key and host file on normal exit. Start a new window with `ssh off` then `ssh on` before running the helper again.

With `ssh on`, the `tezz` account accepts one client key for up to 15 minutes. An idle connection times out after three minutes.

For development on a trusted LAN, use `ssh dev` in step 1. Run `ssh off` first if a timed listener is already active. Verify and approve the client within 90 seconds as usual. Once paired, the listener and authenticated interactive prompt have no time limit. File sharing still requires `ssh share`. Run `ssh off` when finished or to clear a stale connection before pairing a new key. Rebooting clears the pairing and leaves SSH disabled.

In both modes, losing the lease or changing the interface address shuts the service down. A fresh window generates a new host key. If the client cannot reach TEZZOS, check the current address and whether the hotspot isolates clients.

The [server](../drivers/ssh.c) handles `help`, `report`, `version`, `uptime`, `net`, `wifi`, `battery`, `mem`, `gpuinfo`, `lscpu`, `lspci`, `lsblk`, `usb` and `exit`. It supports [public-key authentication](https://www.rfc-editor.org/rfc/rfc4252.html) with [ECDSA P-256 and ECDH P-256](https://www.rfc-editor.org/rfc/rfc5656.html) and OpenSSH AES-128-GCM. It requires hardware randomness. The local user can also enable [limited text file exchange](WORKSPACE_0.1.25.md#ssh-file-exchange). Passwords, arbitrary shell commands, forwarding, SFTP and SSH rekeying are unsupported.

Run `python scratch/test_ssh_vm.py build/input123/final/tezzos.iso --out build/input123/ssh` with the path to your ISO to repeat the QEMU loopback test.

### Reading the input counters

- `mouse` shows the keyboard scanning acknowledgement, i8042 interrupt count, errors, keyboard bytes and auxiliary bytes. A zero interrupt count is normal in polled recovery. Increasing byte counts with poor response point to a problem after capture. The display counters show the number of pixels written and requested by desktop repaint operations, excluding cursor overlays.
- `usb` shows root ports, detected VID/PID pairs and the number of mouse reports. An active device with an increasing report count is sending data. A keyboard or pad on the built-in PS/2 controller does not contribute to USB counts.
- `storage parked` means the unused drive keeps its USB address and the controller has disabled its data endpoints. A USB drive hosting a mounted TEZZFS volume should remain active. `slot quarantined` means the controller failed to confirm a slot release. The driver keeps its memory reserved until release is confirmed or the system reboots.
- `USB poll max ms` and `>=8 ms` report the longest foreground USB poll and the number taking at least eight milliseconds. These exclude the initial scan and explicit disk operations. Rising port events while the hardware is still suggest a noisy port. Timeouts include boot and runtime waits. Hub slices count resumptions of the port worker.
- The mouse report count on each port starts over when that mouse reconnects. The total at the top is cumulative. A nonzero last error is the last xHCI transfer or stop error seen on that port. Code 255 indicates a missing stop reply.
- `usb rescan` asks the background port worker to restart mouse endpoints and retry devices whose identification failed. It leaves active keyboards and mounted or parked storage alone. It does not reset the controller. `mouse reset` is for the PS/2 pointing device.
- With no active xHCI controller, setup stages 0 through 5 mean no controller selected, PCI BAR, mapping or ownership, halt, reset, and queue setup respectively. Per-port stages 1 through 5 mean reset, slot, address, device descriptor and configuration descriptor. Stage 7 means endpoint or device configuration. An unsupported interface can also be a storage device intentionally skipped during recovery.

### Normal desktop checks

Repeat these checks on the Latitude or the previous i5-6300U laptop. No serial cable is required.

1. In Notes, type and edit text. Watch the small blue indicator beside the taskbar clock. If input stops, record whether the indicator keeps blinking and whether F1 opens Terminal. This helps distinguish a lost input stream from a stalled desktop.
2. Press F1 and run `usb`. Plug a USB mouse directly into the laptop, move it, then disconnect and reconnect it. Look for the notification and compare the counts from `usb`. A rising two-note sound uses the PC speaker. Machines that only route audio through an HD Audio codec may be silent. The driver supports boot-protocol mice on xHCI root ports. External hubs and some composite receivers need additional support.
3. Run `wifi` and `net`. Record the PCI subsystem ID and firmware status. For wired testing, connect the cable, select Enable Ethernet in the network panel and check for a DHCP lease. The physical Intel I219-LM (8086:15D7) path is experimental. QEMU exercised DHCP reconnect with the Intel 82540EM.

4. Press F6. If a lease is present, select Ethernet with Tab, then press Enter to disable and again to re-enable it. Close with Esc. Check whether the IP address, gateway and DNS reappear. Open Browser with F5, press Enter to load the default HTTPS page and immediately switch back to Notes to check typing.
5. Try moving a window in outline and live modes. Leave the activity light on for freeze reports. Record the mode, input device, last action and whether the clock advances.

The Intel 8265/8275 (8086:24FD) path identifies the controller and checks the bundled firmware container. The Latitude completed INIT and discovered nearby networks. Joining still needs a physical test. Linux kernel modules depend on Linux kernel interfaces. Copying a module into the ISO cannot supply those interfaces.

The image contains the unmodified [Intel API 36 firmware](https://gitlab.com/kernel-firmware/linux-firmware/-/raw/main/intel/iwlwifi/iwlwifi-8265-36.ucode) and [Intel redistribution notice](../vendor/intel/LICENCE.iwlwifi-firmware). The firmware SHA-256 is `1336afcd028ed094d1fe33893c84c273bb5711be52970040344a75a12f276d56`.

## Desktop controls

| Key | App | Try it |
| --- | --- | --- |
| F1 | Terminal | Type `version`, `clear` twice and `net`. Scroll with the wheel or Page Up and Page Down. |
| F2 | Settings | Change the clock and date format, inspect power status, choose a solid or wave wallpaper, toggle the activity light and switch between outline and live dragging. Settings persist on a mounted TEZZFS home volume. RAM-only sessions reset on reboot. |
| F3 | Notes | Edit text up to 4096 bytes with at most 511 bytes per line. Press Enter to split and Up or Down to move. Use Ctrl+S and check `cat /home/desktop-note.txt` in Terminal. The note survives reboot only with a mounted TEZZFS home volume. |
| F4 | Files | Navigate folders, preview, copy, rename, open files in Notes or import from USB or phone storage. Enter in the name field creates a file. Names take 1–31 bytes. Confirm a deletion before it takes effect. |
| F5 | Browser | Ctrl+L selects the address. Enter opens it, Esc stops a request and Alt+Left or Alt+Right navigates history. Click a link row to follow it. |
| F6 | Network | Click the taskbar network indicator or press F6. Use Tab or arrow keys to select a control and Enter to activate it. Wi-Fi details are selected first. |

Use Ctrl+A, Ctrl+C and Ctrl+V to transfer text between editor fields. Try copying a short note into the Files name field, creating a file and verifying its name with `ls /home`.

## Responsiveness and networking

The event loop services network timers while a page is loading. It limits input batches to 64 events with a time check every eight events and drains at most eight frames per network poll. Outline dragging updates thin edges during motion. The terminal tracks changed text rows and the compositor trims unchanged pixels before scanout.

In one QEMU q35 software-display comparison, the host injected 24 keys per app through QMP. For each key it timed the first changed pixel region in repeated screen captures. Times include host scheduling and screenshot overhead. The p95 is the 23rd sorted sample. These figures cannot predict input latency on a physical laptop.

| App | 0.1.2 median / p95 | 0.1.3 median / p95 |
| --- | --- | --- |
| Terminal | 28.80 / 31.24 ms | 15.74 / 29.27 ms |
| Notes | 16.04 / 29.45 ms | 15.56 / 17.35 ms |

The [freestanding network modules](https://github.com/TezzCorp-Pvt-Ltd/TezzNative/blob/06bf8aef39c4ba7c31ba97332a2fac3f44e760c9/docs/FREESTANDING_NETWORK.md) use kernel Ethernet frames and monotonic milliseconds. Only one HTTP exchange runs at a time. The 1 MiB browser limit includes headers and framing. The other three channels retain their 64 KiB limits. The browser lays out basic HTML as text with printable ASCII glyphs. It supports a limited set of type, class, ID and inline CSS rules for text, whitespace, visibility and alignment. Attribute-free inline scripts can print string literals with document.write and document.writeln. Other scripts are ignored. General CSS layout and process isolation are unavailable. The transport has four TCP channels and link-local IPv6. Browser uses channel zero. Use test pages without private data.

HTTPS uses [BearSSL and embedded Mozilla trust roots](../vendor/TLS.md). Set the RTC to UTC and expose RDRAND in the guest with `-cpu max`. The browser verifies the DNS hostname, certificate chain and validity dates before sending a request. It refuses automatic redirects to plaintext HTTP. TLS 1.3, numeric HTTPS hosts and revocation checks are unavailable. With public Internet access, run `python scratch/test_https_vm.py build/tezzos.iso --out build/tls-live` to load example.com and check rejection of mismatched, expired and untrusted certificates.

Run `tezzc run scratch/test_native_network.tn --bc` from the TEZZOS checkout to exercise parsing without a NIC. For a QEMU end-to-end test, use an e1000 adapter and user networking on a test machine. The restricted network in the README allows DHCP but blocks external browsing. With a local HTTP test server on the host loopback interface at port 18089 and unrestricted QEMU user networking, open `http://10.0.2.2:18089/`. Check that a redirect to a chunked HTML page loads, follow a link, then start a four-second delayed response. Press F1 and run `version` before the page completes.

## 0.1.8 wired mouse verification

TEZZOS configures input devices before starting their report transfers. It waits until after boot storage discovery and keyboard and trackpad setup to start polling them. A connected, unused storage device is deconfigured using the [xHCI Configure Endpoint command, section 4.6.6](https://cdrdv2-public.intel.com/625472/625472_xHCI_Rev1_2b.pdf#page=102). Its slot stays reserved until removal or explicit storage preparation. A failed mouse report gets up to two delayed retries without waiting for an unrelated device to disconnect.

In two QEMU runs the virtual boot drive stayed connected on port 1 and the wired mouse stayed on port 2. One controller had USB 2 ports only and one supported SuperSpeed. Both runs delivered 32 mouse reports before `usb rescan` and 32 more afterward, with zero timeouts. A separate driver test injected a failed transaction on a connected mouse and verified a retry was scheduled while the stick remained parked. See the [release record](https://tezznative.org/download/tezzos/0.1.8/release.json). Physical validation on the Latitude is pending.

## 0.1.7 USB input verification

The foreground now drains up to 16 xHCI events per poll, checking elapsed time every four. Root-port management runs on a separate stack on the same CPU. It yields on reset, settling, command, descriptor and storage probe waits. Each scan yields after four ports and runs at most one new probe. Boot discovery and explicit storage operations still wait synchronously. A failed slot release cannot start a repeated disable loop.

The [release record](https://tezznative.org/download/tezzos/0.1.7/release.json) covers BIOS and UEFI tests. One QEMU run kept a mouse connected while removing and reconnecting a virtual boot drive. Cumulative mouse reports reached 36, 72 and 108 across those three stages. Each stage accepted a keyboard command. The maximum observed USB poll was 1 ms with no timeouts. This measures USB polling in that guest, not end-to-end input latency on the Dell.

In a separate run, six mouse reconnects and twelve PS/2 commands completed with zero i8042 errors. Storage checks restored a note and preferences across cold boots on both USB and SATA. On a disposable extended image the explicit persistence command reclaimed the parked drive. The isolated driver test in `scratch/test_xhci.c` withholds slot and reset replies while delivering mouse input. It also tests event bursts and interleaved disk and hub replies.

## 0.1.6 verification

In an x64 QEMU session with six USB mouse attach and detach cycles and 12 PS/2 keyboard commands, the desktop wrote 1,880,170 of 7,679,232 requested repaint pixels. The keyboard and mouse controller reported zero errors. This measures display traffic for that session.

The following QEMU measurements include capture overhead. Each set uses 24 keystrokes and measures the time from key injection to a visible change in the text region. The small differences are insufficient to establish a speed improvement on the Dell.

| Image | Notes median / p95 | Terminal median / p95 |
| --- | --- | --- |
| 0.1.5 | 15.74 / 26.52 ms | 16.00 / 32.02 ms |
| 0.1.6 | 15.55 / 28.42 ms | 15.79 / 28.42 ms |

The [release record](https://tezznative.org/download/tezzos/0.1.22/release.json) separates the x64 ISO and USB checks. QEMU emulates the display and network interface. A successful run does not establish that the Latitude panel, firmware, I219 or Intel 8265 works. The current desktop still composites in software, and all built-in apps share kernel privileges.

With QEMU VGA requesting 1366 × 768, OVMF reported a pitch of 5464 bytes but the captured display was 1360 pixels wide. That combination produced diagonal bands. The loader now prefers an aligned alternative when available. The same QEMU test selected 1280 × 800 and showed readable Terminal output with COM1 disabled. This is one reproducible display fault. The cause of the original physical black screen remains unconfirmed.

Add `--panel-1366 --usb-storage` to the UEFI verifier command with `tezzos-usb.img` to compare the kernel's reported geometry with the captured frame and exercise the desktop. Run the UEFI USB verifier separately with `--recovery 2`, `--recovery 3`, `--recovery 4` and `--recovery 5`. Repeat 2 and 3 with `--usb` to disable PS/2 and exercise xHCI alone. For normal startup add `--intel-usb` to include a virtual Intel controller alongside the emulated xHCI controller. The USB image path does not require the host USB drive.

Run these checks in the TEZZ-OS directory with the matching SDK.

```sh
tezzc run scratch/test_native_network.tn --bc
tezzc run scratch/test_network_channels.tn --bc
tezzc run scratch/test_browser.tn --bc
tezzc run scratch/test_wireless.tn --bc
```

## Event loop and drivers

The x86-64 TEZZ KERNAL starts from the ELF entry shared by the TEZZOS UEFI loader and the TEZZOS BIOS loader. It initializes x86 SSE state, installs a 64-bit IDT, and sets up the PIC and PIT. Interrupt entry saves general registers and floating-point state before dispatching to TezzNative. Idle waits use bounded pause instructions so polled USB input can recover if timer delivery stops. This may increase idle CPU usage. Serial and polling provide an input path when legacy interrupt delivery is unavailable.

Normal mode initializes the shared i8042 controller after USB handoff. Keyboard commands wait for device replies and the touchpad can be reset independently. Normal and laptop modes capture input during rendering with IRQs and keep polling as a fallback. The desktop compares changed areas against a RAM copy on XRGB displays. It skips unchanged pixels and falls back to the standard blitter if the extra buffer cannot be allocated.

The shared i8042 input queue separates keyboard and auxiliary bytes before decoding. Both decoded queues are available to TezzShell and the desktop. The USB driver maps the PCI xHCI controller into the active page tables, hands off from firmware ownership, and submits control and interrupt transfers through DMA rings. It accepts USB 2 boot keyboards and relative boot mice on root ports, including devices attached after boot. Disconnect releases held keys and buttons. The driver reclaims a device's DMA storage after the controller confirms that its slot is disabled. Input uses the same key and pointer events as i8042. Unsupported interfaces and unavailable controllers leave the other input transports usable.

The active loader supplies the framebuffer address, dimensions, pitch, and RGB masks. TEZZOS validates the mapping and converts XRGB pixels to the reported channel layout. Notes, Settings, Files and Browser use retained XRGB surfaces. Terminal binds the console renderer to a third surface. The physical pointer bounds and display report stay tied to the boot framebuffer. The TezzNative compositor composites changed regions in window order into a kernel-owned scanout backbuffer. The physical allocator reserves the backbuffer and the GUI allocator arena separately from the shell heap. The desktop reads the kernel timer and routes input to the selected window, retaining pointer capture for title-bar drags and control presses. The cursor restores its old region when it moves and redraws when a window update touches it. The wallpaper is rasterized once and restored by damaged span. The terminal moves the text area in four-pixel steps at normal scale, rasterizing the incoming row once per line. Large wheel bursts can skip intermediate positions. Keyboard input settles a pending transition before painting.

The desktop starts after hardware initialization. The shell remains available in a recovery console when no usable framebuffer exists. F1 opens Terminal, F2 opens Settings and F3 opens Notes. Drag titles to move windows. Alt+Tab switches focus and Esc cancels a drag or minimizes the active window. Commands and the desktop share the kernel VFS and privilege level. Hiding a window preserves the app state.

The checked-in desktop glyphs cover printable ASCII in six sizes with four-bit coverage. Run `python desktop/generate-font /path/to/dejavu` with Pillow and DejaVu Sans 2.37 to regenerate them. The graphical shell uses the fixed-cell console font. The ISO runs without host font libraries.

The title bar also provides minimize and maximize controls. Alt+F9 minimizes the active window, and Alt+F10 toggles maximize. A minimized view keeps its contents and can be raised from the taskbar. A maximized window fills the available desktop area and retains its normal bounds for restore. The page allocator supplies each view's framebuffer, while the GUI arena serves its widget tree. Allocation failure leaves the current view usable.

The note editor saves under `/home`. With a TEZZFS volume mounted, Save commits the note to disk and the GUI can reopen it after reboot. Otherwise, the note is kept in RAM for the current session. Display and wireless diagnostics distinguish device discovery from a functioning driver.

The build produces an x64 hybrid ISO for BIOS and UEFI. `tools/make_usb.ps1 -Image` makes a disk image from a checksum-verified ISO. The `-Drive` path stages the x64 UEFI files on a selected non-system USB disk. `-Format` erases the selected USB volume and `-LegacyBios` writes the selected disk's legacy boot sector.

The QEMU checks attach input devices to an empty controller after the desktop starts and reconnect the keyboard and mouse while input is held. Native board boot and display modesetting still require physical validation. The xHCI path covers a single controller with direct root-port devices. USB hubs, touch, vendor GPU drivers, userspace isolation, persistent storage, and the native ARM64 port have separate acceptance work.

[TEZZOS boot handoff](tezzos_vfs_and_baremetal_boot.md) ·
[Intel xHCI specification](https://www.intel.com/content/dam/www/public/us/en/documents/technical-specifications/extensible-host-controler-interface-usb-xhci.pdf)
