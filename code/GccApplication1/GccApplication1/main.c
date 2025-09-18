/*
 * Countdown w/ Keypad + LCD (ATmega2560, no interrupts)
 * LCD: 8-bit on PORTK (D0..D7), RS=PG0, RW=PG1, EN=PG2
 * Keypad 4x3 on PORTL: COLS=PL0..PL2, ROWS=PL3..PL6
 * Timer0: CTC, prescaler 8, OCR0A=124 ? 1 ms tick (polled)
 * Flow: Prompt for step; '#' to confirm; '*' at any time returns to STEP.
 * The entered step X is BOTH the delay (X seconds) and the decrement (?X).
 */

#define F_CPU 1000000UL

#include <avr/io.h>
#include <util/delay.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

/*** -------- LCD pins (8-bit) -------- ***/
#define RS PG0
#define RW PG1
#define EN PG2
#define DATA_DDR   DDRK
#define DATA_PORT  PORTK
#define CTRL_DDR   DDRG
#define CTRL_PORT  PORTG

/*** -------- Keypad pins (4x3) -------- ***/
// Columns: PL0..PL2, Rows: PL3..PL6  (matches your wiring)
#define KP_DDR   DDRL
#define KP_PORT  PORTL
#define KP_PIN   PINL
#define COL_MASK 0x07        // PL0..PL2
#define ROW_MASK 0x78        // PL3..PL6

/*** -------- Timer0: 1ms polled -------- ***/
static inline void timer0_init_1ms_polled(void) {
    TCCR0A = (1<<WGM01);     // CTC mode
    TCCR0B = (1<<CS01);      // prescaler = 8  (1 MHz / 8 = 125 kHz)
    OCR0A  = 124;            // 125 kHz / (124+1) = 1 kHz ? 1 ms
}
static inline void delay_ms_polled(uint32_t ms) {
    while (ms--) {
        TIFR0 = (1<<OCF0A);                 // clear compare flag
        while (!(TIFR0 & (1<<OCF0A))) { }   // wait for match
    }
}

/*** -------- LCD helpers -------- ***/
static inline void lcd_pulse_en(void){
    CTRL_PORT |=  (1<<EN);
    _delay_us(1);
    CTRL_PORT &= ~(1<<EN);
    _delay_us(100);
}
static inline void lcd_write(uint8_t v, uint8_t is_data){
    if (is_data) CTRL_PORT |=  (1<<RS); else CTRL_PORT &= ~(1<<RS);
    CTRL_PORT &= ~(1<<RW);               // write
    DATA_PORT = v;
    lcd_pulse_en();
}
static inline void lcd_cmd(uint8_t c){ lcd_write(c,0); }
static inline void lcd_data(uint8_t d){ lcd_write(d,1); }

static void lcd_init(void){
    DATA_DDR = 0xFF;
    CTRL_DDR |= (1<<RS)|(1<<RW)|(1<<EN);
    _delay_ms(40);
    lcd_cmd(0x38);          // 8-bit, 2 lines, 5x8
    lcd_cmd(0x0C);          // display on, cursor off
    lcd_cmd(0x01); _delay_ms(2);
    lcd_cmd(0x06);          // entry mode
}
static inline void lcd_gotoxy(uint8_t col, uint8_t row){
    uint8_t addr = (row?0x40:0x00) + col;
    lcd_cmd(0x80 | addr);
}
static void lcd_print(const char *s){ while(*s) lcd_data(*s++); }
static void lcd_print_right_aligned_int(int v){
    char line[17];
    snprintf(line, sizeof(line), "%16d", v);
    lcd_gotoxy(0,0); lcd_print(line);
}

/*** -------- Keypad (4x3) -------- ***/
static void keypad_init(void){
    // columns outputs (idle HIGH); rows inputs with pull-ups
    KP_DDR  = (KP_DDR & ~ROW_MASK) | COL_MASK;
    KP_PORT = (KP_PORT & ~COL_MASK) | COL_MASK; // cols high
    KP_PORT |= ROW_MASK;                        // pull-ups on rows
}

// your working mapping:
static const char kp_map[4][3] = {
    {'3','2','1'},
    {'6','5','4'},
    {'9','8','7'},
    {'#','0','*'}
};

static char keypad_getkey(void){
    // scan columns 0..2
    for (uint8_t c = 0; c < 3; c++){
        uint8_t col_bits = 0x07;          // all high
        col_bits &= ~(1<<c);              // current column low
        KP_PORT = (KP_PORT & ~COL_MASK) | col_bits;

        _delay_us(3);
        uint8_t rows = (~KP_PIN) & ROW_MASK; // active low ? invert

        if (rows){
            _delay_ms(12);                // debounce
            rows = (~KP_PIN) & ROW_MASK;
            if (rows){
                uint8_t r;
                if (rows & (1<<3)) r = 0;      // PL3 -> row 0
                else if (rows & (1<<4)) r = 1; // PL4 -> row 1
                else if (rows & (1<<5)) r = 2; // PL5 -> row 2
                else                            r = 3; // PL6 -> row 3

                // wait for release
                while ((~KP_PIN) & ROW_MASK) { _delay_ms(1); }

                // restore columns high
                KP_PORT = (KP_PORT & ~COL_MASK) | 0x07;
                return kp_map[r][c];
            }
        }
    }
    // restore
    KP_PORT = (KP_PORT & ~COL_MASK) | 0x07;
    return 0;
}

/*** -------- Read step (seconds) -------- ***/
// digits to enter X; '#' confirm; '*' backspace while entering
static uint16_t read_step_seconds(void){
    char buf[5] = {0};   // up to 4 digits
    uint8_t len = 0;

    lcd_cmd(0x01); _delay_ms(2);
    lcd_print("STEP/DEC: ");
    lcd_gotoxy(10,0);

    while (1){
        char k = keypad_getkey();
        if (!k) continue;

        if (k >= '0' && k <= '9' && len < 4){
            buf[len++] = k;
            lcd_data(k);
        } else if (k == '*' && len){
            len--; buf[len] = 0;
            lcd_cmd(0x10); lcd_data(' '); lcd_cmd(0x10);
        } else if (k == '#'){
            if (len == 0) return 1;          // default 1 s if empty
            uint32_t s = (uint32_t)atoi(buf);
            if (s == 0) s = 1;
            if (s > 60000) s = 60000;        // clamp
            return (uint16_t)s;
        }
        // ignore A/B/C/D if your keypad ever sends them
    }
}

/*** -------- main -------- ***/
int main(void){
    lcd_init();
    keypad_init();
    timer0_init_1ms_polled();

    while (1) {
        // 1) prompt for step seconds (also decrement amount)
        uint16_t step = read_step_seconds();  // X seconds and X decrement

        // 2) start countdown from 100
        int value = 100;
        lcd_cmd(0x01); _delay_ms(2);
        lcd_print_right_aligned_int(value);

        uint8_t restart = 0;

        while (value > 0) {
            // wait X seconds, but allow '*' to break to STEP prompt
            for (uint32_t ms = 0; ms < (uint32_t)step * 1000UL; ms++) {
                delay_ms_polled(1);
                char k = keypad_getkey();
                if (k == '*') {              // hotkey to re-enter step
                    restart = 1;
                    break;
                }
            }
            if (restart) break;

            // decrement by X
            if (value > (int)step) value -= (int)step; else value = 0;

            // update right-aligned
            lcd_print_right_aligned_int(value);
        }

        if (!restart) {
            lcd_gotoxy(0,1);
            lcd_print("Done");
            delay_ms_polled(800);
        }
        // loop: either Done or '*' ? ask for STEP again
    }
}
