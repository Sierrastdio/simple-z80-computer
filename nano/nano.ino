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

volatile uint8_t receivedByte = 0;
volatile uint16_t writeCount = 0;
volatile bool bytePending = false;

// D12는 PB4/PCINT4. /WR 하강 시점에 I/O 쓰기 데이터를 샘플링한다.
ISR(PCINT0_vect)
{
    const uint8_t pinsB = PINB;

    // /IORQ=0이고 /WR=0인 I/O 쓰기 사이클만 받는다.
    if (!(pinsB & _BV(PB3)) && !(pinsB & _BV(PB4)))
    {
        const uint8_t pinsD = PIND;

        // D0-D5 = Arduino D2-D7 = PD2-PD7
        uint8_t value = (pinsD >> 2) & 0x3F;

        // D6 = Arduino D8 = PB0, D7 = Arduino D10 = PB2
        value |= (pinsB & _BV(PB0)) << 6;
        value |= (pinsB & _BV(PB2)) << 5;

        receivedByte = value;
        ++writeCount;
        bytePending = true;
    }
}

void startZ80Clock()
{
    pinMode(PIN_Z80_CLK, OUTPUT);
    digitalWrite(PIN_Z80_CLK, LOW);

    // Timer1 CTC, OC1A(D9) 토글: 16 MHz / (2 * (79 + 1)) = 100 kHz
    TCCR1A = _BV(COM1A0);
    TCCR1B = _BV(WGM12) | _BV(CS10);
    OCR1A = 79;
    TCNT1 = 0;
}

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
    PCIFR |= _BV(PCIF0);   // 기존 pending 플래그 제거
    PCMSK0 |= _BV(PCINT4); // D12만 감시
    PCICR |= _BV(PCIE0);   // Port B 핀 체인지 인터럽트 허용

    startZ80Clock();
}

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

void showReceivedByte(uint8_t value, uint16_t count)
{
    const char hex[] = "0123456789ABCDEF";

    lcd.setCursor(0, 0);
    lcd.print("OUT data: ");
    lcd.print(hex[value >> 4]);
    lcd.print(hex[value & 0x0F]);
    lcd.print("     ");

    lcd.setCursor(0, 1);
    lcd.print("Writes: ");
    lcd.print(count);
    lcd.print("    ");
}

void loop()
{
    updateButton();

    if (bytePending)
    {
        uint8_t value;
        uint16_t count;

        noInterrupts();
        value = receivedByte;
        count = writeCount;
        bytePending = false;
        interrupts();

        showReceivedByte(value, count);
    }
}