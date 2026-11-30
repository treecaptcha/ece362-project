#include "pico/stdlib.h"
#include "ammeter.h"
#include "bms.h"
#include "voltmeter.h"
#include "screen.h"
#include "visa.h"

void powerDown(){
  // set sensors to low power mode
  voltmeterPowerDown();
  ammeterPowerUp();
  // set BMS to low power mode
  bmsPowerDown();
  // configure switches to power up 
}


int main(void) {
  if (!visa_init()) {
    return 1;
  }

  while (true) {
    visa_poll();
    sleep_ms(1);
  }
}
