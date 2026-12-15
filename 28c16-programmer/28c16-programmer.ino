/* ============================================================================
 * 28C16 EEPROM programmer 
 * (original version by Ben Eater: https://github.com/beneater/eeprom-programmer)
 *
 * Hardware/pinout and address/OE shift-register output format match the
 * original Beneater EEPROM programmer. Operation order is:
 *   erase -> program -> verify -> dump
 * The current payload is a built-in seven-segment lookup table.
 *
 * Implementation changes from the original:
 * - Address shifting uses direct AVR port access and an unrolled 8-bit shift.
 * - Data reads use PIND/PINB; bus direction changes use DDR registers.
 * - Writes load 16-byte pages, skip unchanged data, and poll I/O7 for
 *   completion (20 ms timeout) instead of always waiting 10 ms per byte.
 * - Programmed data is verified; the dump is printed in 16-byte rows.
 * - Serial baud rate is 115200.
 *
 * ============================================================================
 */

#include <Arduino.h>

/* ===== 핀 배치 (변경 없음) ===== */
#define SHIFT_DATA  2 // PD2
#define SHIFT_CLK   3 // PD3
#define SHIFT_LATCH 4 // PD4
#define WE          5 // PORTB bit5 = D13
// 데이터 D0~D7 = D5~D12 : bit0~2 -> PD5~PD7, bit3~7 -> PB0~PB4

#define DATA_BIT  _BV(SHIFT_DATA)
#define CLK_BIT   _BV(SHIFT_CLK)
#define LATCH_BIT _BV(SHIFT_LATCH)
#define WE_BIT    _BV(WE)

#define SIZE 2048 // 28C16 2KB
#define PAGE 16

#define NOP() __asm__ __volatile__("nop\n\t")

/* ===== Data Bus ===== */
static bool outMode = false;


static inline void busInput()
{

    DDRD &= ~0xE0;
    DDRB &= ~0x1F;

    PORTD &= ~0xE0;
    PORTB &= ~0x1F;
    outMode = false;
}

static inline void busOutput()
{

    DDRD |= 0xE0;
    DDRB |= 0x1F;
    outMode = true;
}

static inline byte readBus()
{
    return (PIND >> 5) | ((PINB & 0x1F) << 3);
}
static inline void writeBus(byte d)
{
    PORTD = (PORTD & 0x1F) | ((d & 0x07) << 5);
    PORTB = (PORTB & 0xE0) | (d >> 3);
}

////////////////////////////////////////////////////////////////////

/* ===== 주소 출력: 8비트 완전 전개 시프트 ===== */
static inline void shift8(byte v)
{
#define BIT(m)                  \
    {                           \
        if (v & (m))            \
            PORTD |= DATA_BIT;  \
        else                    \
            PORTD &= ~DATA_BIT; \
        PORTD |= CLK_BIT;       \
        PORTD &= ~CLK_BIT;      \
    }
    BIT(0x80)
    BIT(0x40)
    BIT(0x20)
    BIT(0x10)
    BIT(0x08)
    BIT(0x04)
    BIT(0x02)
    BIT(0x01)
#undef BIT
}

static inline void setAddress(uint16_t a, bool oe)
{
    shift8(((a >> 8) & 0x07) | (oe ? 0x00 : 0x80)); // A8~A10 + OE(bit7, active low)
    shift8(a & 0xFF);                               // A0~A7
    PORTD |= LATCH_BIT;
    PORTD &= ~LATCH_BIT;
}

/* ===== 읽기 ===== */
byte readEEPROM(uint16_t a)
{
    if (outMode)
    {
        busInput();
    }
    setAddress(a, true);
    NOP();
    NOP();
    NOP();
    NOP(); // tACC 대기 (16MHz에서 약 250ns)
    return readBus();
}

/* ===== 한 페이지 쓰기 + DATA polling ===== */
static bool writePage(uint16_t a, const byte *buf, byte n)
{
    setAddress(a, false); // OE 먼저 비활성화
    busOutput();          // 그 다음 버스를 출력으로
    for (byte i = 0;;)
    {
        writeBus(buf[i]);
        PORTB &= ~WE_BIT;
        NOP();
        NOP();
        PORTB |= WE_BIT; // tWP >= 100ns
        if (++i == n)
        {
            break;
        }
        setAddress(a + i, false);
    }

    busInput(); // 완료 대기: I/O7이 마지막 데이터와 같아지면 끝
    setAddress(a + n - 1, true);
    uint32_t t = micros();
    while ((readBus() ^ buf[n - 1]) & 0x80)
    {
        if (micros() - t > 20000UL)
        {
            return false;
        }
    }
    return true;
}

/* ===== 범위 쓰기: 페이지 단위로 분할, 같은 내용이면 건너뜀 ===== */
bool writeBytes(uint16_t a, const byte *src, uint16_t len)
{
    if ((uint32_t)a + len > SIZE)
    {
        return false;
    }
    while (len)
    {
        byte n = PAGE - (a & (PAGE - 1));
        if (n > len)
        {
            n = len;
        }

        bool diff = false;
        for (byte i = 0; i < n; i++)
        {
            if (readEEPROM(a + i) != src[i])
            {
                diff = true;
                break;
            }
        }
        if (diff && !writePage(a, src, n))
        {
            return false;
        }

        a += n;
        src += n;
        len -= n;
    }
    return true;
}

bool verifyBytes(uint16_t a, const byte *src, uint16_t len)
{
    for (uint16_t i = 0; i < len; i++)
    {
        if (readEEPROM(a + i) != src[i])
        {
            return false;
        }
    }
    return true;
}

void eraseAll()
{
    byte ff[PAGE];
    memset(ff, 0xFF, PAGE);
    for (uint16_t a = 0; a < SIZE; a += PAGE)
    {
        if (!writeBytes(a, ff, PAGE))
        {
            Serial.print(F(" FAIL"));
            return;
        }
        if ((a & 0xFF) == 0)
        {
            Serial.print('.');
        }
    }
}

void printContents(uint16_t len)
{
    for (uint16_t base = 0; base < len && base < SIZE; base += 16)
    {
        byte d[16];
        for (byte o = 0; o < 16; o++)
        {
            d[o] = readEEPROM(base + o);
        }
        char buf[80];
        snprintf(buf, sizeof(buf),
            "%03x:  %02x %02x %02x %02x %02x %02x %02x %02x   %02x %02x %02x %02x %02x %02x %02x %02x",
            base, d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7],
            d[8], d[9], d[10], d[11], d[12], d[13], d[14], d[15]);
        Serial.println(buf);
    }
}

/* 공통 애노드 7세그먼트 */
byte segData[] = {0x81, 0xcf, 0x92, 0x86, 0xcc, 0xa4, 0xa0, 0x8f,
    0x80, 0x84, 0x88, 0xe0, 0xb1, 0xc2, 0xb0, 0xb8};
// 공통 캐소드:
// byte segData[] = { 0x7e,0x30,0x6d,0x79,0x33,0x5b,0x5f,0x70,0x7f,0x7b,0x77,0x1f,0x4e,0x3d,0x4f,0x47 };

void setup()
{
    PORTB |= WE_BIT; // WE를 먼저 HIGH로 만든 뒤 출력 전환
    DDRB |= WE_BIT;
    DDRD |= DATA_BIT | CLK_BIT | LATCH_BIT;
    busInput();

    Serial.begin(115200);

    Serial.print(F("Erasing"));
    eraseAll();
    Serial.println(F(" done"));

    Serial.print(F("Programming"));
    bool ok = writeBytes(0, segData, sizeof(segData)) && verifyBytes(0, segData, sizeof(segData));
    Serial.println(ok ? F(" done (verified)") : F(" FAILED"));

    Serial.println(F("Reading EEPROM"));
    printContents(256);
}

void loop()
{
}
