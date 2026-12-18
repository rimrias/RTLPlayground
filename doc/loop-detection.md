# Loop detection

Loop detection periodically sends a small private Ethernet probe from each
enabled, linked port. If the switch receives one of its own probes, the
receiving port is put into the ASIC's disabled forwarding state. This also
covers a probe that returns on its original port.

The feature uses:

- destination `01:80:c2:00:00:0f`
- CPU tag `0x8899` only while crossing the CPU port
- wire EtherType `0x9000`
- a compact payload containing a magic value, version, logical transmit port,
  and the switch MAC address
- a 2-second transmit interval
- CPU-only L2 multicast entries while detection is enabled

Detection starts disabled after boot unless `loopdetect on` is replayed from
the startup configuration. Probe transmission is initially enabled for every
user port; individual ports can be disabled with the per-port command.

A frame is accepted only when its destination, protocol type, source address,
payload switch identity, and frame length all match. The source and embedded
switch ID are both compared with the local base MAC to avoid treating another
switch's probe as a local loop.

## Recovery

Loop-detected blocking is intentionally manual. Disabling loop detection stops
new probes and restores normal multicast forwarding, but it does not restore
ports already blocked by a loop. Use the Loop detection page or a
`loopdetect clear` command to clear them.

Blocking is independent of STP configuration. Turning STP on or off cannot
silently restore a port blocked by loop detection. The link itself stays up so
operators can inspect port and cable state.

The Web UI displays loop-blocked ports in the header port strip using a red
border and `Blocked` state, and it refreshes that state from the loop status
endpoint.

## Web and API

The authenticated `/loop.json` endpoint reports whether detection is enabled,
configured probe ports, blocked ports, link state, and the last
transmit-to-receive port pair.

Configuration and recovery use the existing authenticated `/cmd` endpoint:

```text
loopdetect on
loopdetect off
loopdetect <port> enable
loopdetect <port> disable
loopdetect clear
loopdetect clear <port>
```

`<port>` is the physical/front-panel port number. The firmware converts it to
the switch's logical port number internally, including 10G SFP ports.

The following commands are startup-config commands:

```text
loopdetect on
loopdetect off
loopdetect <port> enable
loopdetect <port> disable
```

The clear commands are runtime-only and are not written to command history.
Therefore rebooting does not preserve a previous loop block:

```text
loopdetect clear
loopdetect clear <port>
```

When the Web UI writes the current command log to flash, it retains only the
latest global `on`/`off` command and the latest `enable`/`disable` command per
port. Existing duplicate `loopdetect` lines are normalized in the same way when
the configuration is saved.
