# Loop detection

RTLPlayground uses the RTL8372/RTL8373 ASIC RLDP implementation. It does
not generate or consume software loop probes on the CPU.

Detection starts disabled after boot unless startup configuration replays
`loopdetect on`. `loop_init()` reads the hardware control/status registers and
mirrors any existing blocked-port bitmap into the firmware state. If the ASIC
does not support RLDP, loop detection remains disabled and ASIC loop commands
are rejected.

## ASIC RLDP

The switchcore performs probe generation and detection. The firmware polls
the ASIC status and enforces port blocking through the switch forwarding-state
register. It uses these registers:

| Register | Use |
| --- | --- |
| `0x106c` | RLDP control; bit 0 enables RLDP, bit 2 selects magic-only versus magic+ID comparison, bit 5 selects SA-moving versus periodic trigger, and bit 6 is the RLPP trap control |
| `0x1070` | auxiliary fields, currently programmed as `0x00000404` |
| `0x1074` | duplicated 16-bit interval fields in milliseconds |
| `0x1078` | per-port transmit mask, one bit per logical port |
| `0x1084` / `0x1088` | 48-bit RLDP identifier/magic derived from the switch MAC |
| `0x108c` | current loop-state port bitmap |
| `0x1090` | loop-enter/`LOOPED_STATE` event bitmap |
| `0x1094` | loop-leave event bitmap |

Enabling ASIC detection configures periodic trigger mode (bit 5 set), keeps the
stock magic-only compare mode (bit 2 clear), and then enables RLDP with bit 0.
The identifier, interval, auxiliary fields, transmit mask, trigger mode, compare
mode, and final enable bit are all read back before the operation succeeds.

Bit 5 is not an RLPP enable bit. The ASIC register map names it `RLDP_MODE`.
RLPP-to-CPU trapping is controlled separately by bit 6 and is not used here;
the firmware observes `0x108c` and enforces forwarding state through `0x5310`.

The configured switch MAC is packed as follows:

```text
MAC       = aa:bb:cc:dd:ee:ff
0x1084    = 0xaabbccdd
0x1088 lo = 0xeeff
```

The upper 16 bits of `0x1088` are preserved. A runtime `mac <address>` command
also programs and readbacks the ASIC identifier before accepting the new switch
MAC, so running ASIC detection does not retain the old MAC. These
registers define the 48-bit RLDP identifier/magic; they do not set the Ethernet
source MAC visible in the ASIC-generated frame.

The firmware polls the read-only loop registers every 100 ms. RTL8373 can keep
the `0x108c` loop-state bit latched after `0x1094` reports that the port left
the loop. The effective blocked bitmap is therefore:

```text
LOOPED_STATE | (LOOP_STATE & ~LEAVE_LOOP_STATE)
```

`0x1090` takes precedence so a new loop entry is not hidden by a leave bit from
the previous loop. A newly set effective port bit:

- increments the detection counter;
- becomes the `lastRx` port;
- flushes the learned L2 entries for that port;
- applies the separate firmware loop-block state in `0x5310`.

Mirroring the ASIC status into the existing loop-block state prevents the Web
status from showing a loop while forwarding remains available. An effective
clear (including a leave bit in `0x1094`) removes the corresponding loop block.
The event registers are used only to reconcile the read-only latch; the
firmware never writes them.

The ASIC transmit mask is controlled by:

```text
loopdetect <port> enable
loopdetect <port> disable
```

These commands perform a read-modify-write at `0x1078` and verify the target bit.
`0x4E1C` is not used for RLDP; it is the VLAN PVID register.
The user-port mask is derived from the selected machine's
`MACHINE_MIN_PORT` through `MACHINE_MAX_PORT`, rather than inferred from a
binary 8372/8373 choice.

### ASIC clear

The current-state register `0x108c` is read-only. The firmware never writes a
status event register to clear a port.

For a blocked copper port, clear performs this sequence:

1. Confirm that the PHY is administratively enabled.
2. Set only the PHY Admin Disable bit in MMD31 register `0xa610`.
3. Wait 100 system ticks (500 ms at the current 200 Hz tick rate).
4. Read `0x108c`, `0x1090`, and `0x1094` again.
5. Restore the PHY Admin state.
6. Return success only if the target port bit is absent from the effective
   bitmap, including a matching `LEAVE_LOOP_STATE` indication.

If the target port is already administratively disabled, the command fails
without re-enabling it. SFP ports also fail because this clear path requires a
copper PHY Admin toggle.

If `LEAVE_LOOP_STATE` already indicates that the port left the loop, the
pending software block is removed without another PHY bounce. Otherwise, the
ASIC re-evaluates a loop on link-down. Therefore clear is loop-group
semantics: clearing one port may clear other ports in the same physical loop.
If detection is still enabled and the cable loop remains present, the ASIC can
detect and block the port again on a later probe.

The `clear` command never reports success from a local state change alone. It
requires the read-only hardware bitmap to change. `clear` without a port first
checks every blocked port, and does not toggle any PHY if one blocked port lacks
a supported clear path.

## Time interval

The interval is configured in seconds:

```text
loopdetect interval <seconds>
```

The supported range is 1-65 seconds.

The upper limit comes from the two 16-bit `0x1074` fields, each written in
milliseconds.

Automatic Recovery Time is not implemented. A blocked port remains blocked
until a successful clear, physical link-down, Admin Disable, or another
hardware loop-state change. It is not reopened by a timer.

## STP interaction

ASIC RLDP and STP cannot be enabled at the same time:

- enabling ASIC RLDP while STP is enabled fails;
- enabling STP while ASIC RLDP is enabled fails.

The firmware loop-block state remains separate from the STP protocol instance.
ASIC loop status is mirrored into that state even while STP is off, ensuring
that a detected loop actually stops forwarding.

## CLI, configuration, and Web API

Supported commands:

```text
loopdetect on
loopdetect off
loopdetect interval <seconds>
loopdetect <port> enable
loopdetect <port> disable
loopdetect clear
loopdetect clear <port>
```

`<port>` is converted from the physical/front-panel port number to the logical
switch port.

The following commands are startup-config commands:

```text
loopdetect on
loopdetect off
loopdetect interval <seconds>
loopdetect <port> enable
loopdetect <port> disable
```

`clear` is runtime-only and is excluded from command history.

When the Web UI writes configuration, it retains:

- the latest `on` or `off`;
- the latest interval;
- the latest enable/disable value for each port.

The authenticated `/loop.json` endpoint contains:

- `on`;
- `interval`;
- `intervalMax` (65);
- detection `count`;
- `lastRx`;
- per-port `probe`, `blocked`, and `link` state.

`lastRx` is the most recently observed newly blocked logical port. ASIC loop
traffic is generated internally, so no transmit-port field is exposed.
