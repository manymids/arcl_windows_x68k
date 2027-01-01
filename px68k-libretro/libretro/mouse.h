#ifndef _WINX68K_MOUSE_H
#define _WINX68K_MOUSE_H

#include <stdint.h>
#include "common.h"

void Mouse_Init(void);
void Mouse_Event(int wparam, float dx, float dy);
void Mouse_SetData(void);
void Mouse_StartCapture(int flag);
void Mouse_GetWaiting(int *dx, int *dy, int *buttons);
void Mouse_SetWaiting(int dx, int dy, int buttons);

#endif /* _WINX68K_MOUSE_H */
