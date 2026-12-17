#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <avr/interrupt.h>

// LCD 주소가 다르면 0x27을 0x3F 등으로 바꾸세요.
LiquidCrystal_I2C lcd(0x27, 16, 2);

// 확인된 Arduino Nano 핀맵
constexpr uint8_t PIN_D0_D6 = 2;   // Z80 D0-D6 -> Arduino D2-D8
constexpr uint8_t PIN_Z80_CLK = 9; // OC1A, Timer1 하드웨어 클록 출력
constexpr uint8_t PIN_Z80_D7 = 10;
constexpr uint8_t PIN_IORQ_N = 11;
constexpr uint8_t PIN_WR_N = 12;
constexpr uint8_t PIN_INT_N = A0;  // Z80 /INT 제어 출력
constexpr uint8_t PIN_BUTTON = 13; // 버튼: D13-GND, INPUT_PULLUP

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

// D12는 PB4/PCINT4. /WR 하강 시점에 I/O 쓰기 데이터를 샘플링한다.
ISR(PCINT0_vect)
{
    const uint8_t pinsB = PINB;

    // /IORQ=0이고 /WR=0인 I/O 쓰기 사이클만 받는다.
    if (!(pinsB & (1 << PB3)) && !(pinsB & (1 << PB4)))
    {
        const uint8_t pinsD = PIND;

        // D0-D5 = Arduino D2-D7 = PD2-PD7
        uint8_t value = (pinsD >> 2) & 0x3F;

        // D6 = Arduino D8 = PB0, D7 = Arduino D10 = PB2
        value |= (pinsB & (1 << PB0)) << 6;
        value |= (pinsB & (1 << PB2)) << 5;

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
    digitalWrite(PIN_Z80_CLK, LOW);
    pinMode(PIN_Z80_CLK, OUTPUT);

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
    pinMode(2, INPUT);
    pinMode(3, INPUT);
    pinMode(4, INPUT);
    pinMode(5, INPUT);
    pinMode(6, INPUT);
    pinMode(7, INPUT);
    pinMode(8, INPUT);
    pinMode(PIN_Z80_D7, INPUT);
    pinMode(PIN_IORQ_N, INPUT);
    pinMode(PIN_WR_N, INPUT);

    pinMode(PIN_BUTTON, INPUT_PULLUP);

    // /INT는 active-low. 평소에는 비활성 High.
    digitalWrite(PIN_INT_N, HIGH);
    pinMode(PIN_INT_N, OUTPUT);

    Wire.begin();
    lcd.init();
    lcd.backlight();
    lcd.setCursor(0, 0);
    lcd.print("Z80 I/O monitor");
    lcd.setCursor(0, 1);
    lcd.print("Waiting for OUT");

    // D12(PB4)의 핀 체인지 인터럽트 활성화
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

    const uint8_t reading = digitalRead(PIN_BUTTON);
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
        digitalWrite(PIN_INT_N, stableState == LOW ? LOW : HIGH);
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


void showMessageAsHex()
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


void showMessageAsAscii()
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
        showMessageAsHex();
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
        showMessageAsAscii();
    }
    else
    {
        showMessageAsHex();
    }
}

/////////////////////////////////////////////////////////////////////////////////////////////////////

void loop()
{
    updateButton();

    updateMessageDisplay();
}
