/* tile.h -- PS5 Media tab web-app shortcut registration (VIUN00001). */
#ifndef VIU_TILE_H
#define VIU_TILE_H

#include <stdint.h>

#define VIU_TILE_ID "VIUL00001"

/* Register (or refresh) the VI-unlock shortcut tile in the PS5 Media tab.
 * Opens http://127.0.0.1:<web_port>/ in the console browser when selected. */
void viu_tile_register(uint16_t web_port);

#endif /* VIU_TILE_H */
