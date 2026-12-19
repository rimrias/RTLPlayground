# Hasivo S600P-4G-1XTG-1SX V1.02

Managed (Web) switch, RTL8372 chipset.

One of the following:
```
make PCB=S600P-4G-1XTG-1SX
make MACHINE=HASIVO_S600W_4GT_1SX_1XGT
make MACHINE=MOKERLINK_2G04210GSMX
```

| Brand | Type | Flash | Comments |
|-------|------|---------|-----|
| Mokerlink | 2G04210GSMX | 2 MB (FM25Q16A) | |
| Mokerlink | POE-2G04210GSMX | 2 MB (FM25Q16A) | unverified |
| Hasivo | S600W-4GT-1SX-1XGT(-SE?) | 2 MB (FM25Q16A) | unverified |
| Hasivo | S600WP-4GT-1SX-1XGT(-SE?) | 2 MB (FM25Q16A) | unverified |

### Photos

#### Mokerlink 2G04210GSMX

* Enclosure
	
  Note: The enclosure labeling may indicate PoE capability but PoE daughterboard and headers are missing; a sticker at the bottom of the enclosure lists the correct (non-PoE) model number

<img src="photos/PCB-S600P-4G-1XTG-1SX/front.jpg" width="600" />

* PCB

  Note: Pin header and cable for TTL-UART (location marked "T17" on the PCB) added after purchase (optional). From left-to-right: Red wire is TX, white GND, black RX. Fourth pin is 3.3V (do not connect). Flash chip location is marked "U6".

<img src="photos/PCB-S600P-4G-1XTG-1SX/pcb_top.jpg" width="600" />
