

void bmsFetch();
/**
 * @return - charge amount
 * 
 * 0 - dead
 * 
 * 1 - medium
 * 
 * 2 - high
 */
int  bmsGetCharge();
int  bmsIsCharging();
int  bmsIsPluggedIn();
void bmsPowerDown();
void bmsPowerUp();