/* libgs.c: the little of libgs that the game uses. */
#include "libgs.h"

void GsGetTimInfo(u_long *im, GsIMAGE *tim)
{
    tim->pmode = *im++;
    if (tim->pmode & 8)
    {
        u_long size = *im;

        tim->cx = ((short *)im)[2];
        tim->cy = ((short *)im)[3];
        tim->cw = ((u_short *)im)[4];
        tim->ch = ((u_short *)im)[5];
        tim->clut = im + 3;
        im += size / 4;
    }
    tim->px = ((short *)im)[2];
    tim->py = ((short *)im)[3];
    tim->pw = ((u_short *)im)[4];
    tim->ph = ((u_short *)im)[5];
    tim->pixel = im + 3;
}
