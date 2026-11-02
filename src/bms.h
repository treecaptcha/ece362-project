

void bms_fetch();
/**
 * @return - charge amount
 * 
 * 0 - dead
 * 
 * 1 - medium
 * 
 * 2 - high
 */
int  bms_get_charge();
int  bms_is_charging();
int  bms_is_plugged_in();
