/* ============================================================================
 * 28C16 EEPROM programmer
 * (original version by Ben Eater: https://github.com/beneater/eeprom-programmer)
 *
 * Hardware/pinout and address/OE shift-register output format match the
 * original Beneater EEPROM programmer. Operation order is:
 *   erase -> program -> verify -> dumps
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

#define DATA_BIT  (1 << SHIFT_DATA)
#define CLK_BIT   (1 << SHIFT_CLK)
#define LATCH_BIT (1 << SHIFT_LATCH)
#define WE_BIT    (1 << WE)

#define SIZE 2048 // 28C16
#define PAGE 16   // 데이터시트 확인 후 32로 올려도 됨 (클수록 빠름)

#define NOP() __asm__ __volatile__("nop\n\t")

/* ===== 데이터 버스 ===== */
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

/* =====================================================================
 *  여기부터 추가된 부분: PC(파이썬)와 통신하는 시리얼 명령 처리
 *
 *  PC -> 아두이노
 *    'I'                                  정보 요청
 *    'W' addrLo addrHi len data[len] sum  쓰기 (sum = addrLo+addrHi+len+data 합의 하위 8비트)
 *    'E' 0xA5                             칩 전체를 0xFF로 지움
 *    'P'                                  (시리얼 모니터용) 처음 256바이트를 텍스트로 출력
 *  아두이노 -> PC (1바이트 상태)
 *    'K' 성공 / 'C' 체크섬 오류 / 'F' 쓰기 실패 / 'V' 검증 실패
 *    'B' 범위·형식 오류 / 'T' 수신 타임아웃
 *    'I'의 응답은 'K' + sizeLo sizeHi page chunk
 * ===================================================================== */
#define CHUNK 64 // 한 번에 받는 최대 바이트 (PAGE의 배수)

static byte rxBuf[CHUNK + 1]; // 데이터 + 체크섬

static void drainInput()
{
    delay(30); // 남은 패킷이 도착할 시간을 주고 버려 동기를 맞춤
    while (Serial.available())
    {
        Serial.read();
    }
}

static void cmdInfo()
{
    Serial.write('K');
    Serial.write((byte)(SIZE & 0xFF));
    Serial.write((byte)(SIZE >> 8));
    Serial.write((byte)PAGE);
    Serial.write((byte)CHUNK);
}

static void cmdWrite()
{
    byte hdr[3];
    if (Serial.readBytes(hdr, 3) != 3)
    {
        drainInput();
        Serial.write('T');
        return;
    }

    uint16_t addr = hdr[0] | ((uint16_t)hdr[1] << 8);
    byte len = hdr[2];
    if (len == 0 || len > CHUNK || (uint32_t)addr + len > SIZE)
    {
        drainInput();
        Serial.write('B');
        return;
    }

    if (Serial.readBytes(rxBuf, len + 1) != (size_t)(len + 1))
    {
        drainInput();
        Serial.write('T');
        return;
    }

    byte sum = hdr[0] + hdr[1] + hdr[2];
    for (byte i = 0; i < len; i++)
    {
        sum += rxBuf[i];
    }
    if (sum != rxBuf[len])
    {
        Serial.write('C');
        return;
    }

    if (!writeBytes(addr, rxBuf, len))
    {
        Serial.write('F');
        return;
    }
    if (!verifyBytes(addr, rxBuf, len))
    {
        Serial.write('V');
        return;
    }
    Serial.write('K');
}

static void cmdErase()
{
    byte key; // 데이터 바이트가 우연히 'E'로 해석되는 사고 방지용 확인 바이트
    if (Serial.readBytes(&key, 1) != 1 || key != 0xA5)
    {
        Serial.write('B');
        return;
    }

    byte ff[PAGE];
    memset(ff, 0xFF, PAGE);
    for (uint16_t a = 0; a < SIZE; a += PAGE)
    {
        if (!writeBytes(a, ff, PAGE))
        {
            Serial.write('F');
            return;
        }
    }
    Serial.write('K');
}

void setup()
{
    PORTB |= WE_BIT; // WE를 먼저 HIGH로 만든 뒤 출력 전환
    DDRB |= WE_BIT;
    DDRD |= DATA_BIT | CLK_BIT | LATCH_BIT;
    busInput();

    Serial.begin(115200);
    Serial.setTimeout(500);
}

void loop()
{
    if (!Serial.available())
    {
        return;
    }
    switch (Serial.read())
    {
        case 'I':
            cmdInfo();
            break;
        case 'W':
            cmdWrite();
            break;
        case 'E':
            cmdErase();
            break;
        case 'P':
            printContents(256);
            break;
        default:
            break; // \r, \n 등은 무시
    }
}
