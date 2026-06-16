# Programmable Digital Dimming Light

A keypad-controlled LED brightness system built on the PIC16F877A microcontroller, developed for the Microprocessors and Microcontrollers course at Istanbul Medipol University.

## Project Description

The user enters a brightness value (0–100) using a 4x4 matrix keypad. The system adjusts the brightness of an RGB LED using hardware PWM, displays the current value on a 16x2 LCD, and provides audio feedback through a buzzer on every keypress.

**Quick set:** Pressing a single digit 1–9 instantly sets brightness to that digit × 10% (e.g. pressing `7` sets 70%).

**Exact set:** Typing multiple digits followed by `#` sets an exact value (e.g. `3`, `5`, `#` sets 35%).

**Clear:** Pressing `*` resets the current input.

## Group Members

| Name | Department | Student ID |
|---|---|---|
| Özge Nil Doğan | COE | 64220077 |
| Ahmet Yasir Eminoğlu | COE | 64220170 |
| Arya Ghazizadeh | COE | 64210017 |

## Hardware

- PIC16F877A microcontroller @ 20 MHz
- 16x2 LCD (8-bit mode) — RS=RA1, RW=RA2, EN=RA3, data on PORTD
- 4x4 matrix keypad — Rows: RB0–RB3 (output), Cols: RB4–RB7 (input)
- RGB LED — RC2 (Red, PWM), RC3 (Green), RC4 (Blue)
- Active buzzer module on RC5

## Peripherals Used

**PWM / CCP1 Module** — Generates a ~10 kHz PWM signal on RC2 to control LED brightness via duty cycle, using Timer2 as the timebase.

**Timer0** — Provides hardware-based keypad debouncing. When a keypress is detected, Timer0 starts counting and overflows after roughly 8–20ms, confirming the key is a genuine press and not mechanical bounce.

**Interrupts** — The Timer0 overflow interrupt (T0IF) triggers the ISR, which signals the main program once debounce is complete.

## Repository Structure

```
.
├── README.md
└── main.c          — Full source code with detailed comments
```

## Tools Used

- MPLAB X IDE with XC8 compiler
- Proteus for circuit simulation
- PICkit 3 for programming the physical PIC16F877A
