#include <stdio.h>
#include "pico/stdlib.h"
#include "bms.h"


void powerDown(){
  // set sensors to low power mode
  // set BMS to low power mode
  // configure switches to power up 
}

int main(){
  
  stdio_uart_init_full(uart0, 115200, 0, 1);

    while (true) {
        printf("Hello from UART0!\r\n");
        sleep_ms(1000);
    }
}