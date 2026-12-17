#!/usr/bin/env python3
"""
Send a .bin file over serial to a 28C16 EEPROM programmer (Arduino) and write it.

Usage examples:
  python eeprom-write.py COM3 boot.bin
  python eeprom-write.py COM3 program.bin --offset 0x100 --pad-to 0x800

Requires: pip install pyserial
Note: Close the Serial Monitor first if it is holding the same port.
"""
import argparse
import sys
import time

import serial

ERRORS = {
    b"C": "Checksum error",
    b"F": "Write failed (DATA polling timeout)",
    b"V": "Verify failed after write (check if PAGE size in sketch exceeds chip size)",
    b"B": "Address or length out of range",
    b"T": "Arduino receive timeout",
    b"":  "No response",
}
RETRYABLE = (b"C", b"T")
MAX_RETRY = 3


def die(msg):
    print(f"\nError: {msg}", file=sys.stderr)
    sys.exit(1)


def get_info(ser):
    """Query 'I' command to get (chip size, page size, chunk size)."""
    for _ in range(5):
        ser.reset_input_buffer()
        ser.write(b"I")
        if ser.read(1) == b"K":
            d = ser.read(4)
            if len(d) == 4:
                return d[0] | (d[1] << 8), d[2], d[3]
        time.sleep(0.3)
    die("No response from programmer (check port, baud rate, and sketch upload)")


def erase(ser):
    ser.timeout = 30  # May take (page count x write cycle) on a programmed chip
    ser.write(b"E\xA5")
    r = ser.read(1)
    if r != b"K":
        die("Erase failed: " + ERRORS.get(r, repr(r)))


def write_chunk(ser, addr, data):
    """Send one packet and wait until Arduino finishes writing and verifying."""
    hdr = bytes([addr & 0xFF, addr >> 8, len(data)])
    csum = (sum(hdr) + sum(data)) & 0xFF
    packet = b"W" + hdr + data + bytes([csum])

    ser.timeout = 5
    for attempt in range(MAX_RETRY):
        ser.write(packet)
        r = ser.read(1)
        if r == b"K":
            return
        if r in RETRYABLE and attempt < MAX_RETRY - 1:
            time.sleep(0.1)
            ser.reset_input_buffer()
            continue
        die(f"Write failed at 0x{addr:04X}: " + ERRORS.get(r, repr(r)))


def main():
    ap = argparse.ArgumentParser(description="Write a .bin file to a 28C16 EEPROM programmer")
    ap.add_argument("port", help="Serial port (e.g., COM3, /dev/ttyUSB0)")
    ap.add_argument("file", help="Path to .bin file to write")
    ap.add_argument("-b", "--baud", type=int, default=115200)
    ap.add_argument("-o", "--offset", type=lambda s: int(s, 0), default=0,
                    help="Start address in EEPROM (default: 0, supports 0x prefix)")
    ap.add_argument("--pad-to", type=lambda s: int(s, 0),
                    help="Pad with 0xFF through this EEPROM end address (exclusive)")
    ap.add_argument("--erase", action="store_true",
                    help="Erase entire chip to 0xFF before writing")
    args = ap.parse_args()

    with open(args.file, "rb") as f:
        data = f.read()
    if not data:
        die("File is empty")
    if args.pad_to is not None:
        if args.pad_to <= args.offset:
            die("--pad-to must be greater than --offset")
        if len(data) > args.pad_to - args.offset:
            die("File is larger than the padded EEPROM region")
        data += b"\xFF" * (args.pad_to - args.offset - len(data))

    try:
        ser = serial.Serial(args.port, args.baud, timeout=2)
    except serial.SerialException as e:
        die(f"Failed to open port: {e}")

    with ser:
        time.sleep(2.0)  # Wait for Arduino reset after opening serial port

        size, page, chunk = get_info(ser)
        print(f"Chip {size} bytes, page {page} bytes, chunk {chunk} bytes")
        if args.offset + len(data) > size:
            die(f"Writing {len(data)} bytes from offset 0x{args.offset:X} "
                f"exceeds chip size ({size} bytes)")

        if args.erase:
            print("Erasing...")
            erase(ser)

        t0 = time.time()
        pos = 0
        while pos < len(data):
            part = data[pos:pos + chunk]
            write_chunk(ser, args.offset + pos, part)
            pos += len(part)
            print(f"\r{pos}/{len(data)} bytes ({pos * 100 // len(data)}%)",
                  end="", flush=True)

        print(f"\nDone, all regions verified OK ({time.time() - t0:.1f}s)")


if __name__ == "__main__":
    main()
