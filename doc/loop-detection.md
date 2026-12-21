# Loop detection

RTLPlayground supports two loop-detection backends:

- **ASIC RLDP/RLPP**: the default on RTL8372/RTL8373.
- **Software**: the existing CPU-generated private probe implementation and the
  fallback for platforms where ASIC RLDP is unavailable.

Detection starts disabled after boot unless startup configuration replays
`loopdetect on`. On the ASIC backend, `loop_init()` also reads the current
hardware control/status registers and mirrors any existing blocked-port bitmap
into the firmware state.

## ASIC RLDP/RLPP backend

The ASIC backend delegates probe generation, detection, and the native RLPP
action to the switchcore. It uses these registers:

| Register | Use |
| --- | --- |
| `0x106c` | RLDP/RLPP control; bit 0 enables RLDP and bit 5 enables RLPP |
| `0x1070` | auxiliary fields, currently programmed as `0x00000404` |
| `0x1074` | duplicated 16-bit interval fields in milliseconds |
| `0x1078` | per-port transmit mask, one bit per logical port |
| `0x1084` / `0x1088` | 48-bit RLDP identifier/magic derived from the switch MAC |
| `0x1090` | read-only looped/blocked-port bitmap |

Enabling ASIC detection performs readback checks for the identifier, interval,
auxiliary fields, and transmit mask. The result is considered enabled only when
both RLDP bit 0 and RLPP bit 5 read back set.

The configured switch MAC is packed as follows:

```text
MAC       = aa:bb:cc:dd:ee:ff
0x1084    = 0xaabbccdd
0x1088 lo = 0xeeff
```

The upper 16 bits of `0x1088` are preserved. A runtime `mac <address>` command
also programs and readbacks the ASIC identifier before accepting the new switch
MAC, so an already-running ASIC backend does not retain the old MAC. These
registers define the 48-bit RLDP identifier/magic; they do not set the Ethernet
source MAC visible in the ASIC-generated frame.

The firmware polls read-only `0x1090` every 100 ms. A newly set port bit:

- increments the detection counter;
- becomes the `lastRx` port;
- flushes the learned L2 entries for that port;
- applies the separate firmware loop-block state in `0x5310`.

Mirroring the ASIC status into the existing loop-block state prevents the Web
status from showing a loop while forwarding remains available. A cleared
`0x1090` bit removes the corresponding loop block.

The ASIC transmit mask is controlled by:

```text
loopdetect <port> enable
loopdetect <port> disable
```

These commands perform a read-modify-write at `0x1078` and verify the target bit.
`0x4E1C` is not used for RLDP; it is the VLAN PVID register.

### ASIC clear

`0x1090` is read-only. The firmware never writes it to clear a port.

For a blocked copper port, clear performs this sequence:

1. Confirm that the PHY is administratively enabled.
2. Set only the PHY Admin Disable bit in MMD31 register `0xa610`.
3. Wait 100 system ticks (500 ms at the current 200 Hz tick rate).
4. Read `0x1090` again.
5. Restore the PHY Admin state.
6. Return success only if the target port bit is clear.

If the target port is already administratively disabled, the command fails
without re-enabling it. SFP ports also fail because this clear path requires a
copper PHY Admin toggle.

The ASIC re-evaluates a loop on link-down. Therefore clear is loop-group
semantics: clearing one port may clear other ports in the same physical loop.
If detection is still enabled and the cable loop remains present, the ASIC can
detect and block the port again on a later probe.

The `clear` command never reports success from a local state change alone. It
requires the read-only hardware bitmap to change.

## Software backend

The Software backend periodically sends a private 60-byte probe from each
enabled, linked, unblocked user port.

It uses:

- destination `01:80:c2:00:00:0f`;
- CPU tag `0x8899` only while crossing the CPU port;
- wire EtherType `0x9000`;
- payload magic `RTLP`, protocol version 2, logical transmit port, switch MAC,
  and a 32-bit token.

The token is generated when detection is enabled and renewed before every
transmit interval. Received probes are consumed and accepted only if the
destination, EtherType, magic, version, source MAC, payload switch identity,
token, transmit port, and frame length are valid.

The Software backend blocks the receive port, flushes its L2 entries, and
applies the same loop-block state used by the ASIC backend. Manual clear removes
that state immediately.

While Software detection is enabled, the L2 multicast entry is configured to
retain normal user-port forwarding and also trap a copy to the CPU.

## Backend switching

The backend is selected with:

```text
loopdetect backend asic
loopdetect backend software
```

Switching:

- preserves the previous enabled/disabled state;
- preserves the complete logical probe-port mask, including an all-zero mask;
- stops and clears the old backend before changing to the new one;
- restores the new backend's enabled state after successful setup;
- clears RLPP bit 5 with readback when leaving the ASIC backend;
- rejects a switch to ASIC if the current interval exceeds 65 seconds.

A switch fails if blocked status cannot be cleared or a required ASIC register
does not read back as requested.

## Time interval

The interval is configured in seconds:

```text
loopdetect interval <seconds>
```

- ASIC backend: 1-65 seconds.
- Software backend: 1-32767 seconds.

The ASIC upper limit comes from the two 16-bit `0x1074` fields, each written in
milliseconds. A Software interval is rejected when attempting to switch to ASIC
until it is reduced to 65 seconds or less.

Automatic Recovery Time is not implemented. A blocked port remains blocked
until a successful clear, physical link-down, Admin Disable, or another
hardware loop-state change. It is not reopened by a timer.

## STP interaction

ASIC RLDP/RLPP and STP cannot be enabled at the same time:

- enabling ASIC RLDP while STP is enabled fails;
- enabling STP while ASIC RLDP is enabled fails.

The firmware loop-block state remains separate from the STP protocol instance.
The ASIC backend mirrors hardware loop status into that state even while STP is
off, ensuring that a detected loop actually stops forwarding.

## CLI, configuration, and Web API

Supported commands:

```text
loopdetect on
loopdetect off
loopdetect backend asic
loopdetect backend software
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
loopdetect backend asic
loopdetect backend software
loopdetect interval <seconds>
loopdetect <port> enable
loopdetect <port> disable
```

`clear` is runtime-only and is excluded from command history.

When the Web UI writes configuration, it retains:

- the latest `on` or `off`;
- the latest backend selection;
- the latest interval;
- the latest enable/disable value for each port.

The authenticated `/loop.json` endpoint contains:

- `on`;
- `backend` (`asic` or `software`);
- `interval`;
- backend-specific `intervalMax`;
- detection `count`;
- `lastTx` and `lastRx`;
- per-port `probe`, `blocked`, and `link` state.

For ASIC detection, the internal transmit port is not exposed, so `lastTx` is
`-1`. `lastRx` is the most recently observed newly blocked logical port.
