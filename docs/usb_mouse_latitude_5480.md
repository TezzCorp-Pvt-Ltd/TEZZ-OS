# Wired USB mouse stops reporting with the boot drive connected

**Status — Deferred, open on physical hardware.** Recorded 16 December 2026.

## What happened on the Dell Latitude 5480

The built-in keyboard and touchpad became responsive after the earlier input
changes. A separate issue remains with a wired USB mouse. The exact build of
the last physical observation is unconfirmed.

| Boot drive | Mouse action | Observed result |
| --- | --- | --- |
| Connected | Leave the mouse attached before boot | No pointer movement from the wired mouse |
| Connected | Plug the mouse in after the desktop appears | Port activity and hub counters change, but mouse reports stay at 0 |
| Removed | Unplug and reconnect the mouse | Movement works and the report count reaches 77 |

The last row records **two actions**. The report does not establish whether
removing the drive alone would restore the mouse. Keep mounted storage
connected. The observed sequence is not an instruction to eject a live disk.

## Evidence and limits

The driver counts a mouse report after matching a transfer to an active mouse
and receiving at least three bytes. Port changes and hub work alone do not
establish successful mouse detection. The physical mouse count, device ID,
port stage and last transfer error are unknown. No root cause is confirmed.

In [0.1.8](https://tezznative.org/download/tezzos/0.1.8/release.json), the
driver reserves the address of unused boot storage, starts input transfers
after the storage scan and supports `usb rescan`. The failure did not reproduce
in QEMU. With the drive left connected, both USB 2 and SuperSpeed-capable
controller tests recorded 32 reports before a rescan and 32 more afterward.
Separate post-boot attachment tests reached 72, 144 and 216 cumulative reports
after attachment, mouse reconnection and a software rescan. Virtual results
do not close the physical issue.

## When work resumes

1. Record `version`, startup choice and the physical ports used. Leave the
   boot drive connected and Ethernet off to isolate input from the Connect
   freeze. Use the built-in keyboard to open Terminal with F1.
2. Run `usb` before and after moving the wired mouse. Capture the complete
   output, including `Mice`, the per-port VID/PID, stage, last error, reports
   and timeouts. Record `mouse` separately for the built-in pointing device.
3. On 0.1.8 or later, run `usb rescan`, wait two seconds, move the mouse
   and repeat `usb`. Compare normal startup with option 2, which skips disk
   mounting and networking while retaining USB input.
4. If `Mice` stays at zero, trace port reset, addressing, descriptors and
   endpoint configuration. If a mouse is active with zero reports, inspect
   the interrupt transfer and its completions. If reports increase without
   movement, inspect event delivery to the desktop.

Close only after the Latitude handles mouse movement, clicks, scrolling and
reconnection with the drive continuously attached, both from cold boot and
when first plugged in at the desktop. The built-in keyboard and touchpad
must remain responsive without manual rescans.

Related code includes [xHCI](../drivers/xhci.c), [pointer input](../lib/mouse.tn)
and the [driver test](../scratch/test_xhci.c). See the
[laptop retest guide](tezz_desktop.md#laptop-retest) for startup modes.
