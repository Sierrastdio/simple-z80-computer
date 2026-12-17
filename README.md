# Simple Z80 Computer

A minimalist 8-bit computer built around a Z80 CPU, a 28C16 EEPROM, and a 62256 SRAM. The project aims to keep the hardware small and understandable while leaving room for a ROM bootloader and programs that run from SRAM.

## Memory map

The Z80 has a 64 KiB address space. The address decoder uses `A15` to divide that space into two equal 32 KiB regions:

| Z80 address range | Size | Address select | Region |
|---|---:|---|---|
| `0000h–7FFFh` | 32 KiB | `A15 = 0` | ROM region |
| `8000h–FFFFh` | 32 KiB | `A15 = 1` | RAM region |

### Physical memory chips

This project uses a 2 KiB 28C16 EEPROM and a 32 KiB 62256 SRAM. The EEPROM is smaller than its 32 KiB CPU region, so its contents are mirrored throughout that region:

| Physical chip | Capacity | CPU address range | Address connections | Mapping |
|---|---:|---|---|---|
| 28C16 EEPROM | 2 KiB | `0000h–7FFFh` | CPU `A0–A10` to EEPROM `A0–A10` | Same 2 KiB repeats 16 times; CPU `A11–A14` are not decoded |
| 62256 SRAM | 32 KiB | `8000h–FFFFh` | CPU `A0–A14` to SRAM `A0–A14` | Entire SRAM appears once in the upper 32 KiB |

The reset vector at `0000h` is in the EEPROM region. For example, CPU addresses `0000h`, `0800h`, `1000h`, and so on select the same EEPROM offset because the 28C16 has no `A11–A14` inputs.

Set the Z80 stack pointer to an address in SRAM before using `CALL`, `PUSH`, interrupts, or other stack operations. The stack grows toward lower addresses. An initial `SP` near `FFFFh` lets it grow down through SRAM; reserve enough room so it cannot run below `8000h` or collide with code/data.

## Planned hardware

| Part | Role |
|---|---|
| Z80 CPU | 8-bit processor with a 16-bit address bus and 8-bit data bus |
| 28C16 | 2K × 8 parallel EEPROM; contains the reset/boot code and program image |
| 62256 | 32K × 8 SRAM; working memory and destination for the copied program |
| 74HC32 | Quad 2-input OR gates; combines active-low memory request with address selection for `/CE` |
| 74HC04 | Hex inverter; generates the complementary `A15` signal |
| Arduino | Supplies the Z80 clock |

The current decode equations use active-low Z80 and memory control signals:

```text
28C16 /CE = /MREQ OR A15
62256 /CE = /MREQ OR /A15
28C16 /OE = /RD
62256 /OE = /RD
28C16 /WE = HIGH     (write disabled during normal operation)
62256 /WE = /WR
```

## Boot and run-from-SRAM plan

The boot flow is:

1. Z80 reset begins execution from EEPROM address `0000h`.
2. Boot code initializes `SP` to an SRAM address.
3. Boot code copies all EEPROM offsets `0100h–07FFh` (1.75 KiB) into SRAM addresses `8000h–86FFh`.
4. Boot code jumps to `8000h`.

Write the boot image at EEPROM offset `0000h`. Assemble each program for its SRAM run address with `org 8000h`, then write its `.bin` at EEPROM offset `0100h`:

```powershell
python eeprom/eeprom-write.py COM3 z80firmware/boot.bin
python eeprom/eeprom-write.py COM3 program.bin --offset 0x100 --pad-to 0x800
```

The program binary must fit in `0700h` bytes. `--pad-to 0x800` fills the unused program area with `0xFF`, so old bytes from a longer program cannot remain and run; it leaves the boot code intact. Do not use `--erase` when updating only a program, because it erases the boot code too. The board currently has no defined UART or other general-purpose I/O peripheral, so output/input facilities remain future work.
