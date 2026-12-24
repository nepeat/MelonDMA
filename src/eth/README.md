# MlxEth.dext

Ethernet over the ConnectX-6 Dx host functions of a BlueField-2 (15b3:a2d6),
as a DriverKit extension separate from MlxRDMA.dext. It shares MelonDMA's
command queue and firmware page code.

Loading it only reads the card. Everything else is an explicit command:

    build/mlxethctl probe      firmware version, health, PCIe link
    build/mlxethctl netup      bring the function up and add a network interface
    build/mlxethctl net        interface name and counters
    build/mlxethctl netdown    remove the interface
    build/mlxethctl down       tear the function down and take its memory back

Add `-f 0` or `-f 1` to act on one function.

## The port needs a link

In DPU mode the card's switch passes nothing between the host and
`pf0hpf`/`pf1hpf` while the matching port, `p0` or `p1`, has no carrier. The
interface still comes up and counts sent packets, with no errors on either
side. Fit a module with a link, or for a test without one, put the port in
internal loopback on the card:

    mlxlink -d 03:00.0 --port_state DN
    mlxlink -d 03:00.0 -l PH
    mlxlink -d 03:00.0 --port_state UP

Undo it with `-l NO` between the same two port commands. `p1` is `03:00.1`.

## Notes

- The representors start with a 256-entry receive ring, which drops packets
  at a few Gbit/s: `ethtool -G pf0hpf rx 8192`.
- Changing the card's eswitch mode disables the function under the driver.
  Run `netdown` and `down` first. Otherwise the driver turns DMA off and
  refuses commands until it is detached.
- After an update, the old version stays attached until `mlxethctl detach`.
  Only detach with an update pending. Otherwise the function is left without a
  driver, and the next install can hand it to macOS's own AppleEthernetMLX5,
  which also works with this card.
- MTU 1500, one queue pair. The card computes and verifies checksums, and cuts
  large TCP sends into frames (TSO). To compare without them:
  `netup --no-tso` or `netup --no-checksum`, which also turns TSO off.
- TSO saves CPU time rather than raising the speed of one stream: a single
  receiver on the card's Arm cores tops out near 5 Gbit/s. Several streams
  together reach about 12 Gbit/s to the card and 20 Gbit/s from it over
  Thunderbolt 3. Both functions share that limit, and raising the PCIe read
  request size from 512 to 4096 bytes does not move it.
