# Digital waveform and protocol analyzer plan

The RP2350B firmware will be written in C using the Pico SDK. The desktop application will use Qt Widgets and C++. The app will communicate with the instrument through NI-VISA over the board's J9 USB connection.

- **Waveform mode** sends an initial input snapshot, then sends the device timestamp and new level only for channels that change.
- **Protocol mode** decodes the selected bus on the device and sends timestamped decoded records. Start with UART, then implement I²C and SPI.

## Board inputs

| Connector pins | GPIO mapping | Planned use |
|---|---|---|
| J8 pins 5, 6, 7, 8 | GPIO16, GPIO18, GPIO17, GPIO19 respectively | First four capture channels |
| J8 pin 1 | Ground | Probe ground reference |
| J11 pins 1–4 | GPIO26–29 | Channel expansion |
| J12 pins 1–2, J13 pin 1 | GPIO38, GPIO39, GPIO40/ADC0 | Channel expansion after validating GPIO bank access and GPIO40 digital configuration |
| J5 pins 1–2 | GPIO0–1 | Available after moving current UART0 logging off these pins |
| J8 pins 3–4 | GPIO6–7 | Shared with the onboard ADC. Exclude from the first release. |
| J10 pins 1–2 | GPIO24–25 | Have pull-ups to 3.3 V. Confirm intended use before exposing them as analyzer inputs. |
| J9 | USB | Host connection |

Configure the analyzer pins as inputs. Verify board input voltage limits and supported logic levels before bench testing. Use connector and pin numbers in the UI so users can match channels to the board. [KiCad netlist](<circuit-design/ECE 362 Final Project.net>) · [Current firmware entry point](src/main.c)

## Capture firmware

1. **Acquire GPIO samples.** Prototype fixed-rate sampling with PIO and DMA on J8 GPIO16–19. Use a device tick derived from the sample clock, with tick zero at the first sample. Compare successive samples in C and preserve changes observed in the same sample as one event. Set supported sample rates and channel counts from bench measurements.
2. **Encode waveform events.** At capture start send the enabled-channel mask, tick rate, and initial levels. Each subsequent event includes a tick, a changed-channel mask, and the new levels of those channels. Batch events for transfer. Send the final tick on orderly stop so the app can extend the last levels through idle periods.
3. **Decode protocols on the device.** Feed capture events and elapsed sample time into the selected decoder so it can resolve bits during steady levels. Make pin assignments and decoder settings configurable. Include start and end ticks, decoded data, and status in each record.

   | Decoder | Settings | Records |
   |---|---|---|
   | UART | RX input, baud rate, data bits, parity, stop bits | Bytes with parity and framing status |
   | I²C | SCL and SDA inputs | START, repeated START, address and direction, bytes, ACK/NACK, STOP |
   | SPI | SCLK, chip select, and selected data lines, plus clock mode, bit order, and word size | Words by direction, chip-select boundaries, and incomplete-word status |

4. **Handle backpressure.** Keep USB writes outside the capture path and use bounded buffers. Report capture or transmission overflow. Resume waveform rendering only after a fresh level snapshot and reset the decoder when the underlying samples have a gap. Keep device debug output off the binary data stream.

## VISA connection and wire format

Use USB CDC on J9 and open the board as a serial VISA resource such as `ASRL…::INSTR`. Confirm enumeration and a command round trip on the target lab computer at the start of the project. This plan assumes that a VISA serial resource satisfies the project requirement. Confirm the required resource class before USB bring-up if the rubric specifies `USB…::INSTR` or `USB…::RAW`. [NI-VISA serial resources](https://www.ni.com/docs/en-US/bundle/ni-visa/page/programming-serial-devices-in-visa.html)

- Link the NI-VISA C API into the Qt app. Use `viOpenDefaultRM`, `viFindRsrc`, and `viOpen` for discovery and connection. Use an identification request to confirm the selected resource is the analyzer. Close all VISA handles on disconnect.
- Use `viRead` and `viWrite` with finite timeouts. Disable termination characters and serial end modes that alter binary transfers. Handle partial reads, multiple frames in one read, and partial writes. [NI-VISA binary transfer settings](https://www.ni.com/en/support/documentation/supplemental/06/termination-characters-in-ni-visa.html)
- Define a binary frame header with protocol version, message type, payload length, capture ID, and sequence number. Specify byte order, field widths, maximum payload size, and error codes before implementing either side.
- Support identification and capability discovery, configure, start, stop, acknowledgments, and errors. Stream initial state, edge batches or decoded record batches, gap notifications, and capture-end messages. Reject invalid configuration and require a stop before changing capture mode.
- Use sequence numbers and gap notifications to represent missing data. If a disconnect interrupts capture, show that the capture ended early and start a new session after reconnecting.

## Qt desktop application

- **Connection and controls.** Show available VISA resources, connection state, mode, channel selection, capture settings, and start/stop controls. Surface device and VISA errors in the UI.
- **I/O and parsing.** Own the VISA session on a Qt worker thread. Parse and validate frames incrementally, then deliver batches to the UI thread using queued signals.
- **Waveform view.** Reconstruct digital step traces from the starting levels and timestamped changes. Provide pan, zoom, and time cursors. Mark missing intervals and resume from a confirmed state. Bound displayed capture history so long acquisitions remain responsive.
- **Protocol view.** Show timestamped decoded records with direction, data, and error status where applicable. Provide filtering or search for longer captures.

## Implementation milestones and verification

| Milestone | Acceptance checks |
|---|---|
| 1. VISA bring-up | J9 enumerates on the target computer. The Qt app opens the VISA resource, completes an identification round trip with a binary payload, and reconnects after unplugging. |
| 2. One waveform channel | Verify both initial levels, rising and falling edges, a capture with no edges, and the final tick against a known signal. Confirm that the stream contains only the initial state and subsequent changes, plus status and end messages. |
| 3. Four J8 waveform channels | Verify the physical pin order and simultaneous changes. Measure minimum detectable pulse width, sustained edge rate through VISA, and behavior under backpressure. Confirm gap display and recovery. |
| 4. UART protocol mode | Compare device-decoded bytes and timestamps against known input. Exercise framing errors, parity errors, and incomplete frames. Verify that the device sends decoded records in this mode. |
| 5. I²C and SPI | Test I²C addresses, repeated starts, and ACK/NACK. Test SPI clock modes, word sizes, and chip-select boundaries. Verify mode changes and recovery after an interrupted transaction. |
| 6. Channel expansion | Confirm pin ownership and electrical behavior for each added input. Measure capture timing for the expanded pin groups and publish the supported channel and rate combinations in the app. |

## Current protocol firmware and bench wiring

The protocol firmware uses fixed J8 pins. Connect the target ground to **J8 pin 1** and use 3.3 V logic. J8 pins 5–8 are shared across protocols. Connect one bus at a time. The standalone LCD breadboard demo also uses these GPIOs, so keep that display disconnected from the shared pins during protocol testing.

| Protocol | Fixed J8 wiring | First bench check |
|---|---|---|
| UART | TX pin 5 (GPIO16), RX pin 7 (GPIO17) | Connect a separate 3.3 V UART adapter with TX and RX crossed. Start the receive console and send a known byte from the adapter. Stop capture, switch to Peer, and send hex bytes back. |
| I²C | SDA pin 5 (GPIO16), SCL pin 7 (GPIO17) | Use external pull-ups to 3.3 V. In Spy, check address, direction, data and ACK/NACK against a known transaction. In Master, start at 100 kHz and write to a known 7-bit target. Set Read bytes and send a register address to verify repeated-start readback. |
| SPI | MISO pin 5 (GPIO16), active-low CS pin 7 (GPIO17), SCK pin 6 (GPIO18), MOSI pin 8 (GPIO19) | In Spy, compare both data directions against a known slow transaction at the selected word size. In Master, start at 100 kHz and verify MOSI, MISO, and CS timing. A MOSI-to-MISO loopback can verify that each transmitted word is read back. Use an external CS pull-up to hold the peripheral deselected between writes. |

UART supports 5–8 data bits, optional even or odd parity, and one or two stop bits. SPI supports the four clock modes and either bit order with 4–16 bits per word. The Master bus clock is adjustable from 10–400 kHz for I²C and 10–10,000 kHz for SPI. SPI returns one MISO word per MOSI word. In Master mode, enter one hex value per word, for example `1234 ABCD` at 16 bits. The Spy decoder uses the same word-size setting. I²C supports write-only, read-only, and write-then-read transfers with a repeated START. When a device needs dummy SPI clocks to return data, append the dummy bytes required by its datasheet. The firmware releases the shared pins after a write. UART TX is driven during the send, so an external idle-high pull-up may be needed at the receiver between sends.

The firmware records decoded bytes using a microsecond clock relative to Start. Record timestamps reflect when the firmware observed the decoded byte. I²C and SPI spy decoding uses GPIO interrupts. Start with slow clock rates and measure reliable capture rates on the bench. The device reports software queue drops. Protocol capture stops on command or after approximately three seconds without a host poll. The Waveform tab still uses the synthetic capture.

## Scope mode

**J13 pin 1** connects directly to GPIO40/ADC0 on the RP2350B. Use **J8 pin 1** as the board ground. Keep the input between ground and the board's nominal 3.3 V ADC supply. The netlist shows a direct ADC connection, so use external attenuation or level shifting when a signal can exceed that range.

The Qt Scope tab requests blocks of 512 raw ADC samples over VISA. Firmware uses the ADC FIFO and DMA, and reports the effective sample rate for the time axis. Select 1–500 kS/s before starting. The view refreshes with independent blocks and uses a nominal voltage scale. To verify the scale and timing, apply a known DC level and then a ground-referenced waveform within the input range.
