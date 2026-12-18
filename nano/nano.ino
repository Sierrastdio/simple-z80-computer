#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <avr/interrupt.h>


LiquidCrystal_I2C lcd(0x27, 16, 2);


#define Z80_D0_BIT     PD2 // Nano D2
#define Z80_D1_BIT     PD3 // Nano D3
#define Z80_D2_BIT     PD4 // Nano D4
#define Z80_D3_BIT     PD5 // Nano D5
#define Z80_D4_BIT     PD6 // Nano D6
#define Z80_D5_BIT     PD7 // Nano D7
#define Z80_D6_BIT     PB0 // Nano D8
#define Z80_CLK_BIT    PB1 // Nano D9 (OC1A)
#define Z80_D7_BIT     PB2 // Nano D10
#define Z80_IORQ_N_BIT PB3 // Nano D11
#define Z80_WR_N_BIT   PB4 // Nano D12
#define BUTTON_BIT     PB5 // Nano D13
#define Z80_INT_N_BIT  PC0 // Nano A0

constexpr uint8_t RX_BUFFER_SIZE = 128;
volatile uint8_t rxBuffer[RX_BUFFER_SIZE];
volatile uint8_t rxHead = 0;
volatile uint8_t rxTail = 0;
volatile uint16_t droppedWrites = 0;

uint8_t messageBuffer[RX_BUFFER_SIZE];
uint8_t messageLength = 0;
bool messageReady = false;
bool messageActive = false;
bool displayAscii = false;
unsigned long displayPhaseStarted = 0;

// Nano D12(PB4)는 PCINT4. /WR 하강 시점에 I/O 쓰기 데이터를 샘플링한다.
ISR(PCINT0_vect)
{
    const uint8_t pinsB = PINB;

    // /IORQ=0이고 /WR=0인 I/O 쓰기 사이클만 받는다.
    if (!(pinsB & (1 << Z80_IORQ_N_BIT)) && !(pinsB & (1 << Z80_WR_N_BIT)))
    {
        const uint8_t pinsD = PIND;

        // Z80 D0-D5 = Nano D2-D7 = PD2-PD7
        uint8_t value = (pinsD >> Z80_D0_BIT) & 0b0011'1111;

        // Z80 D6 = Nano D8 = PB0, D7 = Nano D10 = PB2
        value |= (pinsB & (1 << Z80_D6_BIT)) << 6;
        value |= (pinsB & (1 << Z80_D7_BIT)) << 5;

        const uint8_t nextHead = (rxHead + 1) & (RX_BUFFER_SIZE - 1);
        if (nextHead != rxTail)
        {
            rxBuffer[rxHead] = value;
            rxHead = nextHead;
        }
        else if (droppedWrites != 0xFFFF)
        {
            ++droppedWrites;
        }
    }
}

void startZ80Clock()
{
    DDRB |= (1 << Z80_CLK_BIT);
    PORTB &= ~(1 << Z80_CLK_BIT);

    // Timer1 CTC, OC1A(D9) 토글: 16 MHz / (2 * (79 + 1)) = 100 kHz
    TCCR1A = (1 << COM1A0);
    TCCR1B = (1 << WGM12) | (1 << CS10);
    OCR1A = 79;
    TCNT1 = 0;
}

/////////////////////////////////////////////////////////////////////////////////////////////////////

void setup()
{
    // Z80 버스 신호는 입력으로만 읽는다.
    DDRD &= ~0b11111100; // Nano D2-D7 = PD2-PD7
    DDRB &= ~((1 << Z80_D6_BIT) | (1 << Z80_D7_BIT) |
        (1 << Z80_IORQ_N_BIT) | (1 << Z80_WR_N_BIT)); // Nano D8, D10-D12

    DDRB &= ~(1 << BUTTON_BIT); // Nano D13
    PORTB |= (1 << BUTTON_BIT); // INPUT_PULLUP

    // /INT는 active-low. 평소에는 비활성 High.
    DDRC |= (1 << Z80_INT_N_BIT);
    PORTC |= (1 << Z80_INT_N_BIT);

    Wire.begin();
    lcd.init();
    lcd.backlight();
    lcd.setCursor(0, 0);
    lcd.print("Z80 I/O monitor");
    lcd.setCursor(0, 1);
    lcd.print("Waiting for OUT");

    // D12(PB4) Pin Change Interrupt.
    PCIFR |= (1 << PCIF0);   // 기존 pending 플래그 제거
    PCMSK0 |= (1 << PCINT4); // D12만 감시
    PCICR |= (1 << PCIE0);   // Port B 핀 체인지 인터럽트 허용

    // LCD, 버튼, OUT 수신 버퍼 설정을 모두 끝낸 뒤 Z80 실행 시작
    startZ80Clock();
}

/////////////////////////////////////////////////////////////////////////////////////////////////////

void updateButton()
{
    static uint8_t lastReading = HIGH;
    static uint8_t stableState = HIGH;
    static unsigned long changedAt = 0;

    const uint8_t reading = (PINB & (1 << BUTTON_BIT)) ? HIGH : LOW;
    const unsigned long now = millis();

    if (reading != lastReading)
    {
        lastReading = reading;
        changedAt = now;
    }

    if ((now - changedAt) >= 30 && reading != stableState)
    {
        stableState = reading;

        // 버튼 누르는 동안 /INT를 Low로 유지, 놓으면 High로 해제
        if (stableState == LOW)
        {
            PORTC &= ~(1 << Z80_INT_N_BIT);
        }
        else
        {
            PORTC |= (1 << Z80_INT_N_BIT);
        }
    }
}


bool dequeueByte(uint8_t &value)
{
    bool available = false;

    noInterrupts();
    if (rxTail != rxHead)
    {
        value = rxBuffer[rxTail];
        rxTail = (rxTail + 1) & (RX_BUFFER_SIZE - 1);
        available = true;
    }
    interrupts();

    return available;
}


void collectMessage()
{
    uint8_t value;
    while (!messageReady && dequeueByte(value))
    {
        if (value == 0)
        {
            messageReady = messageLength != 0;
            continue;
        }

        if (messageLength < sizeof(messageBuffer))
        {
            messageBuffer[messageLength++] = value;
        }
    }
}


void showMessageAsHEX()
{
    const char hex[] = "0123456789ABCDEF";

    lcd.clear();
    for (uint8_t i = 0; i < messageLength && i < 16; ++i)
    {
        lcd.setCursor((i % 8) * 2, i / 8);
        lcd.print(hex[messageBuffer[i] >> 4]);
        lcd.print(hex[messageBuffer[i] & 0x0F]);
    }
}


void showMessageAsASCII()
{
    lcd.clear();
    for (uint8_t i = 0; i < messageLength && i < 32; ++i)
    {
        lcd.setCursor(i % 16, i / 16);
        lcd.print(messageBuffer[i] >= 32 && messageBuffer[i] <= 126
                ? (char)messageBuffer[i]
                : '.');
    }
}


void updateMessageDisplay()
{
    const unsigned long now = millis();
    collectMessage();

    if (!messageActive && messageReady)
    {
        messageActive = true;
        displayAscii = false;
        displayPhaseStarted = now;
        showMessageAsHEX();
        return;
    }

    if (!messageActive || now - displayPhaseStarted < 1000)
    {
        return;
    }

    displayPhaseStarted = now;
    displayAscii = !displayAscii;
    if (displayAscii)
    {
        showMessageAsASCII();
    }
    else
    {
        showMessageAsHEX();
    }
}

/////////////////////////////////////////////////////////////////////////////////////////////////////

void loop()
{
    updateButton();

    updateMessageDisplay();
}
