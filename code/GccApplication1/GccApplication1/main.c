#define F_CPU 1000000UL   // Proteus MCU clock must also be set to 1 MHz
#include <avr/io.h>
#include <util/delay.h>
#include <stdio.h>
#include <stdlib.h>

/*** LCD pins (8-bit) ***/
#define RS PG0
#define RW PG1
#define EN PG2
#define DATA_DDR   DDRK
#define DATA_PORT  PORTK
#define CTRL_DDR   DDRG
#define CTRL_PORT  PORTG

/*** Keypad on PORTL (4x3) ***/
// Columns: PL0..PL2, Rows: PL3..PL6 (from your screenshot)
#define KP_DDR   DDRL
#define KP_PORT  PORTL
#define KP_PIN   PINL
#define COL_MASK 0x07        // PL0..PL2
#define ROW_MASK 0x78        // PL3..PL6

/*** ---- Timer0: 1ms tick via polling (no interrupts) ---- ***/
static inline void timer0_init_1ms_polled(void) {
	TCCR0A = (1<<WGM01);     // CTC
	TCCR0B = (1<<CS01);      // prescaler = 8
	OCR0A  = 124;            // 1ms at 1MHz/8
}
static inline void delay_ms_polled(uint32_t ms) {
	while (ms--) {
		TIFR0 = (1<<OCF0A);                  // clear match flag by writing 1
		while (!(TIFR0 & (1<<OCF0A))) { }    // wait until it sets
	}
}

/*** ---- LCD helpers ---- ***/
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
	lcd_cmd(0x38);          // 8-bit, 2 lines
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

/*** ---- Keypad (4x3) ---- ***/
static void keypad_init(void){
	// Columns outputs (idle HIGH), rows inputs with pull-ups
	KP_DDR  = (KP_DDR & ~ROW_MASK) | COL_MASK;
	KP_PORT = (KP_PORT & ~COL_MASK) | COL_MASK; // columns HIGH
	KP_PORT |= ROW_MASK;                        // enable pull-ups on rows
}

static const char kp_map[4][3] = {
	{'3','2','1'},
	{'6','5','4'},
	{'9','8','7'},
	{'#','0','*'}
};

static char keypad_getkey(void){
	// For each column, drive LOW and read rows (active low)
	for (uint8_t c = 0; c < 3; c++){
		// Make current column LOW, others HIGH
		uint8_t col_bits = 0x07;      // three columns = 0..2
		col_bits &= ~(1<<c);          // current low
		KP_PORT = (KP_PORT & ~COL_MASK) | col_bits;

		_delay_us(3);                 // settle
		uint8_t raw = ~KP_PIN;        // invert to get active-high sense
		uint8_t rows = raw & ROW_MASK;

		if (rows){
			_delay_ms(12);            // debounce
			raw = ~KP_PIN;
			rows = raw & ROW_MASK;
			if (rows){
				// Decode which row bit is set among PL3..PL6
				uint8_t r;
				if (rows & (1<<3)) r = 0;      // PL3 -> row A
				else if (rows & (1<<4)) r = 1; // PL4 -> row B
				else if (rows & (1<<5)) r = 2; // PL5 -> row C
				else r = 3; // PL6 -> row D

				// Wait for release
				while ( ((~KP_PIN) & ROW_MASK) ) { _delay_ms(1); }

				// Restore columns HIGH
				KP_PORT = (KP_PORT & ~COL_MASK) | 0x07;
				return kp_map[r][c];
			}
		}
	}
	// Restore columns HIGH
	KP_PORT = (KP_PORT & ~COL_MASK) | 0x07;
	return 0;
}

/*** Read step (seconds). Digits 0–9; '#'=OK; '*'=backspace ***/
static uint16_t read_step_seconds(void){
	char buf[5] = {0};   // allow up to 4 digits
	uint8_t len = 0;

	lcd_cmd(0x01);
	_delay_ms(2);
	lcd_print("STEP: ");
	lcd_gotoxy(6,0);

	while (1){
		char k = keypad_getkey();
		if (!k) continue;

		if (k >= '0' && k <= '9' && len < 4){
			buf[len++] = k;
			lcd_data(k);
			} else if (k == '*' && len){
			len--; 
			buf[len] = 0;
			
			lcd_cmd(0x10); 
			lcd_data(' '); 
			lcd_cmd(0x10);
			
			} else if (k == '#'){
			if (len == 0) return 1;              // default 1s if empty
			uint32_t s = (uint32_t)atoi(buf);
			if (s == 0) s = 1;
			if (s > 60000) s = 60000;            // clamp (safety)
			return (uint16_t)s;
		}
	}
}

/*** -------- main -------- ***/
int main(void){
	lcd_init();
	keypad_init();
	timer0_init_1ms_polled();

	// 1) Prompt for step (seconds)
	uint16_t step = read_step_seconds();


	int value = 100;
	lcd_cmd(0x01); _delay_ms(2);
	lcd_print_right_aligned_int(value);

	uint8_t restart = 0;

	while (value > 0) {
		// wait X seconds, but allow '*' to interrupt
		for (uint32_t ms = 0; ms < (uint32_t)step * 1000UL; ms++) {
			delay_ms_polled(1);
			char k = keypad_getkey();
			if (k == '*') { restart = 1; break; }
		}
		if (restart) break;

		// <<< only this line changes >>>
		if (value > (int)step) value -= (int)step; else value = 0;

		lcd_print_right_aligned_int(value);
	}

	lcd_gotoxy(0,1); lcd_print("Done");
	while (1) { }
}
