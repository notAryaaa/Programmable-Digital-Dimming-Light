/*
 * ============================================================
 *  PROJECT  : Programmable Digital Dimming Light
 *  COURSE   : Microprocessors and Microcontrollers
 *  SCHOOL   : Istanbul Medipol University
 *  DATE     : Spring 2026
 *
 *  GROUP MEMBERS:
 *    Ozge Nil DOGAN       COE  64220077
 *    Ahmet Yasir EMINOGLU COE  64220170
 *    Arya Ghazizadeh      COE  64210017
 *
 * ============================================================
 *  PROJECT DESCRIPTION:
 *    A keypad-controlled LED brightness system built on the
 *    PIC16F877A microcontroller. The user enters a brightness
 *    value (0-100) using a 4x4 matrix keypad. The system
 *    adjusts the RGB LED brightness using hardware PWM and
 *    displays the current value on a 16x2 LCD screen.
 *    A buzzer provides audio feedback on every keypress.
 *
 *  HARDWARE:
 *    - PIC16F877A microcontroller @ 20 MHz
 *    - 16x2 LCD (8-bit mode) on PORTD
 *      RS=RA1, RW=RA2, EN=RA3
 *    - 4x4 Matrix Keypad
 *      Rows: RB0-RB3 (output), Cols: RB4-RB7 (input)
 *    - RGB LED: RC2=Red (PWM), RC3=Green, RC4=Blue
 *    - Active Buzzer Module on RC5
 *
 * ============================================================
 *  PERIPHERALS USED (required by project specification):
 *
 *  1. PWM / CCP1 Module
 *     - Controls the Red channel of the RGB LED via RC2
 *     - Uses CCP1 in PWM mode with Timer2 as the timebase
 *     - PWM frequency = Fosc / (4 * (PR2+1) * prescaler)
 *                     = 20MHz / (4 * 125 * 4) = ~10 kHz
 *     - 10 kHz is well above the visible flicker threshold
 *     - Duty cycle formula: duty = percent * 5 (maps 0-100%)
 *     - duty is a 10-bit value split across CCPR1L and CCP1CON
 *
 *  2. Timer0
 *     - Used as a hardware debounce timer for the keypad
 *     - Mechanical buttons "bounce" when pressed, producing
 *       multiple false signals in the first ~10-20ms
 *     - Timer0 is started when a keypress is first detected
 *     - It overflows after ~20ms (preload=100, prescaler=1:256)
 *     - Tick period = (4/20MHz) * 256 = 51.2 us
 *     - Overflow after: (256-100) * 51.2us = ~8ms per overflow
 *     - Config: internal clock, prescaler 1:256, preload 100
 *
 *  3. Interrupts (Timer0 Overflow - T0IF)
 *     - The ISR (Interrupt Service Routine) handles Timer0
 *     - When Timer0 overflows, the ISR fires automatically
 *     - ISR sets debounce_done=1 to signal getKey()
 *     - getKey() was waiting for this signal before confirming
 *       the keypress, ensuring bounce is fully settled
 *     - This is hardware-level debouncing via the interrupt
 *       system, not a blocking software delay
 *
 * ============================================================
 *  HOW THE SYSTEM WORKS (step by step):
 *
 *  SINGLE DIGIT MODE (quick set):
 *    Press 1-9 -> brightness instantly set to x10%
 *    Example: press 7 -> brightness = 70%
 *
 *  MULTI DIGIT MODE (exact set):
 *    Press 0 first, or any digit followed by more digits
 *    Press # to confirm
 *    Example: press 3, press 5, press # -> brightness = 35%
 *    Values above 100 show "Invalid!" and long beep
 *
 *  CLEAR:
 *    Press * at any time to reset input buffer
 *
 * ============================================================
 *  KEYPAD LAYOUT:
 *    1  2  3  A
 *    4  5  6  B
 *    7  8  9  C
 *    *  0  #  D
 *
 *  Key roles:
 *    0-9 : digit input
 *    #   : ENTER / confirm value
 *    *   : CLEAR input buffer
 *    A,B,C,D : not used
 * ============================================================
 */

#include <xc.h>
#include <string.h>   // for memset(), strcmp()
#include <stdlib.h>   // for atoi() - converts string to integer
#include <stdio.h>    // for sprintf() - formats numbers as strings

/* ============================================================
 *  CONFIGURATION BITS
 *  These are hardware fuse settings burned into the PIC.
 *  They configure the chip before any code runs.
 * ============================================================ */
#pragma config FOSC  = HS     // High-Speed crystal oscillator (20 MHz)
#pragma config WDTE  = OFF    // Watchdog Timer disabled
#pragma config PWRTE = ON     // Power-up Timer enabled (stabilizes startup)
#pragma config BOREN = ON     // Brown-out Reset enabled (protection)
#pragma config LVP   = OFF    // Low-Voltage Programming disabled
#pragma config CPD   = OFF    // Data EEPROM code protection off
#pragma config WRT   = OFF    // Flash write protection off
#pragma config CP    = OFF    // Code protection off

/* _XTAL_FREQ tells the compiler the crystal frequency.
 * This is used internally by __delay_ms() and __delay_us()
 * to calculate the correct number of instruction cycles. */
#define _XTAL_FREQ 20000000   // 20 MHz crystal

/* ============================================================
 *  PIN DEFINITIONS
 *  Giving names to pins makes the code easier to read and
 *  easier to change if hardware is rewired.
 * ============================================================ */

/* LCD control pins on PORTA */
#define RS  RA1   // Register Select: 0=command, 1=data
#define RW  RA2   // Read/Write:      0=write,   1=read (always 0 here)
#define EN  RA3   // Enable pulse:    latches data into LCD on falling edge

/* Output devices on PORTC */
#define BUZZER    RC5   // Active buzzer module (HIGH = beep)
#define LED_GREEN RC3   // Green channel of RGB LED
#define LED_BLUE  RC4   // Blue channel of RGB LED
// RC2 is the Red channel, controlled by the CCP1/PWM hardware module

/* ============================================================
 *  KEYPAD MAP
 *  Maps physical row/column position to the key character.
 *  Row 0 is the top row, Col 0 is the leftmost column.
 *
 *  Physical layout:
 *    1  2  3  A     <- Row 0
 *    4  5  6  B     <- Row 1
 *    7  8  9  C     <- Row 2
 *    *  0  #  D     <- Row 3
 *       ^  ^
 *  Col: 0  1  2  3
 * ============================================================ */
const char KEYMAP[4][4] = {
    {'7', '8', '9', 'A'},   // Row 0: top row
    {'4', '5', '6', 'B'},   // Row 1
    {'1', '2', '3', 'C'},   // Row 2
    {'*', '0', '#', 'D'}    // Row 3: bottom row
};

/* ============================================================
 *  GLOBAL VARIABLES
 *  'volatile' tells the compiler this variable can be changed
 *  at any time by the ISR, so never cache or optimize it away.
 * ============================================================ */

/* Set to 1 by the Timer0 ISR when debounce period is done.
 * getKey() polls this flag and waits for it to become 1. */
volatile unsigned char debounce_done = 0;

/* ============================================================
 *  TIMER0 - DEBOUNCE TIMER
 *
 *  Timer0 is an 8-bit timer (counts 0 to 255, then overflows).
 *  We preload it with 100 so it only needs to count 156 more
 *  ticks before overflowing and triggering the interrupt.
 *
 *  With prescaler 1:256 and 20 MHz crystal:
 *    One Timer0 tick = (4 / 20,000,000) * 256 = 51.2 microseconds
 *    Time to overflow = (256 - 100) * 51.2us = ~8ms
 *  This 8ms delay is enough to let button bounce settle.
 * ============================================================ */
void Timer0_Start(void)
{
    TMR0 = 100;              // preload: timer counts from 100 to 255
    INTCONbits.T0IF = 0;    // clear any previous Timer0 overflow flag
    INTCONbits.T0IE = 1;    // enable Timer0 overflow interrupt
}

/* ============================================================
 *  INTERRUPT SERVICE ROUTINE (ISR)
 *
 *  This function runs automatically when an interrupt fires.
 *  The '__interrupt()' keyword tells the compiler to generate
 *  the correct entry/exit code for an ISR.
 *
 *  We only handle one interrupt source: Timer0 overflow (T0IF).
 *  When Timer0 overflows after the debounce period:
 *    - Disable and clear the Timer0 interrupt
 *    - Set debounce_done = 1 to wake up getKey()
 *
 *  Always check BOTH the flag (T0IF) AND the enable bit (T0IE)
 *  to make sure we only handle interrupts we actually enabled.
 * ============================================================ */
void __interrupt() ISR(void)
{
    /* Check if Timer0 overflow interrupt fired */
    if(INTCONbits.T0IF && INTCONbits.T0IE)
    {
        INTCONbits.T0IE = 0;    // disable Timer0 interrupt until next keypress
        INTCONbits.T0IF = 0;    // clear the overflow flag (must clear manually)
        debounce_done   = 1;    // signal getKey() that debounce is complete
    }
}

/* ============================================================
 *  LCD FUNCTIONS
 *
 *  The HD44780 LCD works in 8-bit parallel mode here.
 *  PORTD carries the 8 data bits.
 *  RS, RW, EN on PORTA control the operation mode.
 *
 *  To send a byte to LCD:
 *    1. Set RS (0=command, 1=character data)
 *    2. Set RW = 0 (we always write, never read)
 *    3. Put the byte on PORTD
 *    4. Pulse EN high then low -> LCD latches the data
 * ============================================================ */

/* Generate the Enable pulse that tells LCD to read PORTD */
void lcdEnable(void)
{
    EN = 1;             // EN goes HIGH
    __delay_us(5);      // hold for at least 1us (we use 5 for safety)
    EN = 0;             // EN falls LOW -> LCD latches the data
    __delay_ms(2);      // wait for LCD to process the command
}

/* Send a command byte to the LCD (RS=0 means command mode)
 * Commands include: clear screen, set cursor position, etc. */
void lcdCommand(unsigned char cmd)
{
    RS    = 0;          // RS=0: this is a command, not a character
    RW    = 0;          // RW=0: we are writing to the LCD
    PORTD = cmd;        // put command byte on the data bus
    lcdEnable();        // pulse EN to send it
}

/* Send a single character to the LCD (RS=1 means data mode)
 * The LCD draws the character at the current cursor position */
void lcdChar(unsigned char data)
{
    RS    = 1;          // RS=1: this is character data
    RW    = 0;          // RW=0: writing
    PORTD = data;       // put ASCII character on the data bus
    lcdEnable();        // pulse EN to send it
}

/* Send a null-terminated string to LCD character by character */
void lcdPrint(const char *str)
{
    while(*str)         // loop until null terminator '\0'
        lcdChar(*str++); // send char, then advance pointer
}

/* Send the "clear display" command and wait for it to finish
 * (clear takes longer than other commands, needs 2ms delay) */
void lcdClear(void)
{
    lcdCommand(0x01);   // 0x01 = clear display command
    __delay_ms(2);      // wait for LCD to finish clearing
}

/* Initialize the LCD from power-up state.
 * Must follow the HD44780 initialization sequence exactly. */
void lcdInit(void)
{
    __delay_ms(20);         // wait for LCD power-up to complete
    lcdCommand(0x38);       // 8-bit mode, 2 lines, 5x8 font
    lcdCommand(0x0C);       // display ON, cursor OFF, blink OFF
    lcdCommand(0x06);       // entry mode: auto-increment cursor, no shift
    lcdClear();             // clear any garbage from display
}

/* ============================================================
 *  PWM / CCP1 MODULE
 *
 *  The CCP1 (Capture/Compare/PWM) module generates a PWM
 *  signal on pin RC2. The signal rapidly switches between
 *  HIGH and LOW. The ratio of HIGH time to total period
 *  is the "duty cycle" which controls LED brightness.
 *
 *  50% duty = LED at half brightness
 *  100% duty = LED fully on
 *  0% duty   = LED fully off
 *
 *  PWM Period is set by Timer2 and PR2 register:
 *    Fpwm = Fosc / (4 * (PR2+1) * prescaler)
 *         = 20MHz / (4 * 125 * 4)
 *         = 10,000 Hz = 10 kHz
 *  10 kHz is fast enough that the human eye sees smooth light,
 *  not flickering.
 *
 *  The duty cycle is a 10-bit value (0-1023):
 *    - Upper 8 bits stored in CCPR1L
 *    - Lower 2 bits stored in CCP1CON<5:4>
 *    - For 0-100% input: duty = percent * 5
 *      (because 100% * 5 = 500, and 500 in 10-bit = full duty
 *       for PR2=124 with prescale 4)
 * ============================================================ */

/* Initialize CCP1 in PWM mode with Timer2 as timebase */
void pwmInit(void)
{
    TRISCbits.TRISC2 = 0;   // RC2 must be output for PWM signal
    PR2     = 124;           // sets PWM period (frequency = ~10 kHz)
    CCPR1L  = 0;             // start with 0% duty cycle (LED off)
    CCP1CON = 0x0C;          // 0x0C = 0000 1100: CCP1 in PWM mode
    T2CON   = 0x05;          // 0x05 = 0000 0101: Timer2 ON, prescaler 1:4
}

/* Set PWM duty cycle from a percentage (0 to 100)
 * This directly controls how bright the red LED channel is */
void pwmSetDuty(unsigned char percent)
{
    unsigned int duty;

    if(percent > 100) percent = 100;    // clamp to valid range

    /* Convert percentage to 10-bit duty count
     * Formula: duty = percent * 4 * (PR2+1) / 100
     *               = percent * 4 * 125 / 100
     *               = percent * 5                */
    duty = (unsigned int)percent * 5;

    /* Split 10-bit duty value into CCP1 registers:
     * Upper 8 bits -> CCPR1L
     * Lower 2 bits -> CCP1CON bits 5:4            */
    CCPR1L  = (unsigned char)(duty >> 2);
    CCP1CON = (CCP1CON & 0xCF) | ((duty & 0x03) << 4);
}

/* ============================================================
 *  RGB LED BRIGHTNESS
 *  Red channel uses hardware PWM for smooth analog dimming.
 *  Green and Blue are simple on/off to follow Red visually.
 *  All three together produce white light at varying intensity.
 * ============================================================ */
void setRGBBrightness(unsigned char percent)
{
    pwmSetDuty(percent);                        // Red: smooth PWM dimming
    LED_GREEN = (percent > 0) ? 1 : 0;         // Green: on if any brightness
    LED_BLUE  = (percent > 0) ? 1 : 0;         // Blue:  on if any brightness
}

/* ============================================================
 *  BUZZER FEEDBACK
 *  The buzzer module beeps when its I/O pin is HIGH.
 *  Short beep = valid keypress feedback
 *  Long beep  = invalid input warning
 * ============================================================ */
void beep(void)
{
    BUZZER = 1;         // turn buzzer on
    __delay_ms(80);     // hold for 80ms (short beep)
    BUZZER = 0;         // turn buzzer off
}

void beepLong(void)
{
    BUZZER = 1;         // turn buzzer on
    __delay_ms(400);    // hold for 400ms (long warning beep)
    BUZZER = 0;         // turn buzzer off
}

/* ============================================================
 *  KEYPAD SCANNER
 *
 *  The 4x4 keypad has 4 row wires and 4 column wires.
 *  A key press connects one row wire to one column wire.
 *
 *  Scanning algorithm:
 *    1. Set all rows HIGH
 *    2. Pull one row LOW
 *    3. Read all 4 column pins
 *    4. If a column reads LOW, that row+col key is pressed
 *    5. Repeat for each row
 *
 *  Rows are on RB0-RB3 (output).
 *  Columns are on RB4-RB7 (input with internal pull-ups).
 *  Pull-ups keep columns HIGH when no key is pressed.
 *  A pressed key connects row (LOW) to column, pulling it LOW.
 * ============================================================ */
char scanKeypad(void)
{
    unsigned char row, col, cols;

    for(row = 0; row < 4; row++)
    {
        PORTB  = (PORTB | 0x0F);    // set all rows HIGH (bits 0-3)
        PORTB &= ~(1 << row);       // pull current row LOW
        __delay_us(10);             // wait for signal to settle

        cols = (PORTB >> 4) & 0x0F; // read upper nibble (RB4-RB7 = cols)

        if(cols != 0x0F)            // 0x0F means all cols HIGH = no press
        {
            PORTB = (PORTB | 0x0F); // restore rows before returning
            for(col = 0; col < 4; col++)
            {
                if(!(cols & (1 << col)))    // find which col is LOW
                    return KEYMAP[row][col]; // return the mapped character
            }
        }
    }

    PORTB = (PORTB | 0x0F);   // restore all rows high
    return 0;                  // no key pressed
}

/* ============================================================
 *  GET KEY WITH TIMER0 HARDWARE DEBOUNCE
 *
 *  When a mechanical button is pressed, the metal contacts
 *  "bounce" and produce multiple rapid open/close signals
 *  in the first 5-20ms. Without debouncing, one press would
 *  register as many presses.
 *
 *  This function uses Timer0 + ISR for hardware debouncing:
 *
 *  Step 1: Poll scanKeypad() until a key is first detected
 *  Step 2: Start Timer0 (hardware timer, ~8ms countdown)
 *  Step 3: Wait for Timer0 ISR to set debounce_done flag
 *  Step 4: Re-scan keypad to confirm key is STILL pressed
 *          (if it was bounce/noise it will be gone by now)
 *  Step 5: Wait for the key to be physically released
 *  Step 6: Return the confirmed key character
 * ============================================================ */
char getKey(void)
{
    char k;

    /* Step 1: wait until a key is initially detected */
    while((k = scanKeypad()) == 0);

    /* Step 2: start Timer0 for hardware debounce */
    debounce_done = 0;      // reset the flag
    Timer0_Start();         // starts Timer0, ISR will fire in ~8ms

    /* Step 3: wait for ISR to signal debounce complete */
    while(!debounce_done);  // CPU waits here (ISR sets this to 1)

    /* Step 4: re-scan - confirm key is still held after debounce */
    k = scanKeypad();
    if(k == 0) return 0;    // was noise, not a real press

    /* Step 5: wait for the key to be fully released */
    while(scanKeypad() != 0);
    __delay_ms(10);         // brief post-release settle time

    /* Step 6: return the confirmed key */
    return k;
}

/* ============================================================
 *  LCD DISPLAY HELPERS
 *  These functions handle the specific screens the system shows.
 * ============================================================ */

/* Show the current brightness percentage on the LCD
 * Line 1: "Brightness:"
 * Line 2: "70%"  (example) */
void displayBrightness(unsigned char percent)
{
    char buf[16];           // buffer to build the number string

    lcdClear();
    lcdCommand(0x80);       // 0x80 = move cursor to row 0, col 0
    lcdPrint("Brightness:");

    lcdCommand(0xC0);       // 0xC0 = move cursor to row 1, col 0
    sprintf(buf, "%d%%", percent);  // format: "70%" (%% prints literal %)
    lcdPrint(buf);
}

/* Show the input buffer while user is typing
 * Line 1: "Enter (0-100):"
 * Line 2: "35_"  (example, _ is the cursor) */
void displayInput(char *inputBuf)
{
    lcdClear();
    lcdCommand(0x80);       // row 0, col 0
    lcdPrint("Enter value:");

    lcdCommand(0xC0);       // row 1, col 0
    lcdPrint(inputBuf);     // show digits typed so far
    lcdPrint("_");          // underscore acts as a text cursor
}

/* ============================================================
 *  MAIN FUNCTION
 *  Entry point. Configures all hardware, then runs the
 *  main loop forever waiting for keypad input.
 * ============================================================ */
void main(void)
{
    /* --- PORT DIRECTION CONFIGURATION ---
     * TRIS registers control pin direction.
     * TRIS bit = 0 -> pin is OUTPUT
     * TRIS bit = 1 -> pin is INPUT               */

    ADCON1 = 0x06;              // configure PORTA as digital (not analog)

    TRISA  = 0x00;              // PORTA all outputs (LCD control: RS, RW, EN)
    TRISD  = 0x00;              // PORTD all outputs (LCD data bus D0-D7)
    TRISC  = 0x00;              // PORTC all outputs (PWM, LEDs, buzzer)

    /* Explicitly set individual PORTC pins for clarity */
    TRISCbits.TRISC2 = 0;       // RC2 = PWM output (Red LED)
    TRISCbits.TRISC3 = 0;       // RC3 = output (Green LED)
    TRISCbits.TRISC4 = 0;       // RC4 = output (Blue LED)
    TRISCbits.TRISC5 = 0;       // RC5 = output (Buzzer)

    /* Keypad port configuration:
     * RB0-RB3 = row outputs (we drive these)
     * RB4-RB7 = column inputs (we read these)
     * TRISB = 1111 0000 = 0xF0                  */
    TRISB  = 0xF0;

    /* Enable internal weak pull-up resistors on PORTB.
     * This keeps column pins HIGH when no key is pressed.
     * nRBPU = 0 means pull-ups are ENABLED (active low bit) */
    OPTION_REGbits.nRBPU = 0;

    /* Initialize all port output values */
    PORTA = 0x00;
    PORTB = 0xFF;   // all rows HIGH, cols will be pulled up
    PORTC = 0x00;
    PORTD = 0x00;

    /* --- TIMER0 CONFIGURATION ---
     * Used for keypad debounce timing.
     * T0CS = 0: use internal instruction clock (Fosc/4)
     * PSA  = 0: prescaler assigned to Timer0 (not WDT)
     * PS   = 111: prescaler ratio = 1:256
     * Timer0 is not started yet, only configured here.   */
    OPTION_REGbits.T0CS = 0;        // internal clock source
    OPTION_REGbits.PSA  = 0;        // prescaler goes to Timer0
    OPTION_REGbits.PS   = 0b111;    // prescaler 1:256
    INTCONbits.T0IE     = 0;        // Timer0 interrupt disabled for now
    INTCONbits.T0IF     = 0;        // clear any stale Timer0 flag

    /* Enable global interrupts - allows ISR to run when T0IF fires */
    INTCONbits.GIE = 1;

    /* --- INITIALIZE PERIPHERALS --- */
    pwmInit();      // configure CCP1/Timer2 for PWM output
    lcdInit();      // send initialization sequence to LCD

    /* --- WELCOME SCREENS ---
     * Show project name for 2 seconds, then usage hint */
    lcdCommand(0x80); lcdPrint(" Digital Dimmer");
    lcdCommand(0xC0); lcdPrint("  System Ready ");
    __delay_ms(2000);
    lcdClear();

    lcdCommand(0x80); lcdPrint("1-9: quick set");
    lcdCommand(0xC0); lcdPrint("XX#: exact set");
    __delay_ms(2000);

    /* --- STATE VARIABLES --- */
    unsigned char brightness = 0;   // current brightness 0-100%
    char inputBuf[4];               // typed digits buffer (max 3 digits + null)
    unsigned char inputLen = 0;     // how many digits user has typed so far
    char key;                       // current key pressed
    unsigned int value;             // parsed numeric value from inputBuf

    memset(inputBuf, 0, sizeof(inputBuf));  // clear buffer to all zeros

    /* Set initial state: everything off, show 0% */
    pwmSetDuty(0);
    LED_GREEN = 0;
    LED_BLUE  = 0;
    BUZZER    = 0;
    displayBrightness(0);

    /* ============================================================
     *  MAIN LOOP
     *  Runs forever. Each iteration:
     *    1. Wait for a valid (debounced) keypress via getKey()
     *    2. Beep to confirm key was received
     *    3. Process the key based on what it is
     * ============================================================ */
    while(1)
    {
        /* Block here until a debounced key is confirmed.
         * getKey() uses Timer0 + ISR internally for debounce. */
        key = getKey();

        /* If getKey() returned 0, it was noise - skip it */
        if(key == 0) continue;

        /* Short beep to acknowledge the keypress */
        beep();

        /* ---- * KEY: CLEAR INPUT BUFFER ---- */
        if(key == '*')
        {
            /* Reset the input buffer and length counter */
            inputLen = 0;
            memset(inputBuf, 0, sizeof(inputBuf));

            /* Show confirmation message on LCD */
            lcdClear();
            lcdCommand(0x80); lcdPrint("Input Cleared!");
            lcdCommand(0xC0); lcdPrint("Enter value:");
            __delay_ms(1000);

            /* Return to showing current brightness */
            displayBrightness(brightness);
        }

        /* ---- DIGIT KEYS 0-9 ---- */
        else if(key >= '0' && key <= '9')
        {
            if(inputLen == 0 && key != '0')
            {
                /* SINGLE DIGIT SHORTCUT MODE:
                 * If no digits typed yet and key is 1-9,
                 * treat it as a quick x10 multiplier.
                 * Press 7 = 70%, press 3 = 30%, etc.
                 * This matches the project spec behavior. */
                value      = (unsigned int)(key - '0') * 10;
                brightness = (unsigned char)value;
                setRGBBrightness(brightness);   // update LED immediately
                displayBrightness(brightness);  // update LCD
            }
            else if(inputLen < 3)
            {
                /* MULTI-DIGIT INPUT MODE:
                 * Accumulate digits into inputBuf.
                 * Max 3 digits because max value is 100.
                 * Show the buffer on LCD as user types. */
                inputBuf[inputLen++] = key;     // add digit to buffer
                inputBuf[inputLen]   = '\0';    // keep null-terminated
                displayInput(inputBuf);         // show current input
            }
        }

        /* ---- # KEY: CONFIRM / ENTER ---- */
        else if(key == '#')
        {
            if(inputLen > 0)
            {
                /* Parse the typed string into an integer.
                 * atoi("35") returns 35, atoi("100") returns 100 */
                value = (unsigned int)atoi(inputBuf);

                if(value > 100)
                {
                    /* Invalid input: value exceeds maximum brightness.
                     * Give a long warning beep and show error. */
                    beepLong();
                    lcdClear();
                    lcdCommand(0x80); lcdPrint("Invalid! Max=100");
                    lcdCommand(0xC0); lcdPrint("Try again:");
                    __delay_ms(1000);
                    displayBrightness(brightness); // show previous brightness
                }
                else
                {
                    /* Valid input: update brightness */
                    brightness = (unsigned char)value;
                    setRGBBrightness(brightness);   // update LED
                    displayBrightness(brightness);  // update LCD
                }

                /* Always clear input buffer after # is pressed */
                inputLen = 0;
                memset(inputBuf, 0, sizeof(inputBuf));
            }
            else
            {
                /* # pressed with no digits typed - nothing to confirm */
                lcdClear();
                lcdCommand(0x80); lcdPrint("No input!");
                lcdCommand(0xC0); lcdPrint("Enter a value:");
                __delay_ms(1000);
                displayBrightness(brightness);
            }
        }

        /* A, B, C, D keys and +, -, / are intentionally ignored */

    } /* end while(1) */
}

