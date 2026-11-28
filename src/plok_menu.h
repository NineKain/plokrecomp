/* Plok -- F1 settings menu (pixel-art, game-owned).
 * Hooks into SnesDesktopHostGame.menu_*; see src/gun_menu.c. */
#pragma once
#include <stdint.h>
#include "desktop/sdl_compat.h"

#ifdef __cplusplus
extern "C" {
#endif

void PlokMenu_Open(void);
int  PlokMenu_IsOpen(void);
void PlokMenu_Event(const SDL_Event *ev, int pad_button);
const uint32_t *PlokMenu_Panel(int *w, int *h);

/* Aspect ratio setting, shared with the presenter in main.c. */
enum { kPlokAspect_Auto, kPlokAspect_4x3, kPlokAspect_16x9, kPlokAspect_16x10,
       kPlokAspect_21x9, kPlokAspect_Count };
int    PlokMenu_BlackEdges(void);      /* SIDE EDGES = BLACK: original 4:3 picture only */
void   PlokMenu_ApplyEdges(void);      /* per-frame widescreen margin policy */
int    PlokMenu_AspectMode(void);      /* effective mode (4x3 when widescreen is off) */
double PlokMenu_FixedAspect(void);     /* displayed w/h of a fixed mode; 0 for Auto */
int    PlokMenu_WindowBaseWidth(void);
int    PlokMenu_WideActors(void);      /* draw actors in the margins */
int    PlokMenu_HudCorners(void);      /* pin the BG3 HUD to the frame corner */
int    PlokMenu_ViewSlide(void);       /* slide the view at room edges */ /* window width at scale 1 (height is 224) */

#ifdef __cplusplus
}
#endif
