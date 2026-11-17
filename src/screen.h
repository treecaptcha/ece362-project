/**
 * Set the screen to display data type based on info in google doc
 * When set to off, turn off backlight.
 * 
 * Also reset the stored value to 0.0
 */
void setScreen(int num);

/**
 * Set the value to be displayed on the screen
 */
void setScreenValue(double num);

/**
 * Set the charge value 
 */
void setScreenBatteryAmount(int num);

/**
 *
 * Set the is-charging indicator
 */
void setScreenIsCharging(int num);

/**
 * Set the is-plugged-in indicator
 */
void setScreenIsPluggedIn(int num);

/**
 * Update the drawing on the screen preferably using dma
 */
void screenDraw();