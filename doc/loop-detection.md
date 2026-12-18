# Loop detection

Loop detection periodically sends a small private Ethernet probe from each
enabled port. If the switch receives one of its own probes on another port, the
receiving port is put into the ASIC's disabled forwarding state.

The feature uses:

- destination `01:80:c2:00:00:0f`
- CPU tag `0x8899` only while crossing the CPU port
- wire EtherType `0x9000`
- a compact payload containing a magic value, version, logical transmit port,
  and the switch MAC address
- a 2-second transmit interval

A frame is accepted only when its destination, protocol type, source address,
payload switch identity, and frame length all match. The source and embedded
switch ID are both compared with the local base MAC to avoid treating another
switch's probe as a local loop.

## Recovery

Loop-detected blocking is intentionally manual. Disabling loop detection stops
new probes and CPU trapping but does not restore blocked ports. Use the Loop
detection page to clear one blocked port or all blocked ports.

Blocking is independent of STP configuration. Turning STP on or off cannot
silently restore a port blocked by loop detection. The link itself stays up so
operators can inspect port and cable state.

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

`loopdetect on`, `loopdetect off`, and per-port enable/disable commands are startup-config
commands. Clear commands are runtime-only and are not written to command
history, so rebooting does not preserve a previous block. Physical port
numbers are accepted consistently with the rest of the command interface.
