/* A line one pixel wide, for ATIM6.DRV and ATIM6XP.DLL. The file that
 * includes this has clip, a RECT or RECTL, and Box( left, top, right, bottom ),
 * and defines TIES_LEFT for the rule of Windows XP. With
 * LINE_RUNS that draws a line inside the clip from its second run on.
 * SPDX-License-Identifier: MIT */

/* A line without its last point. Half way between two pixels GDI takes the
 * upper one, on a steep line Windows 98 the one on the side of the upper end
 * and Windows XP the left one. How the chip's own lines decide that is not known, so a slanted one is drawn as
 * boxes, one for each run of pixels in a row or column. */
static void Line( int x0, int y0, int x1, int y1 )
{
    int     dx = x1 - x0, dy = y1 - y0, xs = 1, ys = 1, major, minor, err, left, run;
    int     first, past, bias;

    if( !dy ) {
        if( dx > 0 )
            Box( x0, y0, x1, y0 + 1 );
        else
            Box( x1 + 1, y0, x0 + 1, y0 + 1 );
        return;
    }
    if( !dx ) {
        if( dy > 0 )
            Box( x0, y0, x0 + 1, y1 );
        else
            Box( x0, y1 + 1, x0 + 1, y0 + 1 );
        return;
    }
    if( (x0 < clip.left && x1 < clip.left) || (x0 >= clip.right && x1 >= clip.right) ||
        (y0 < clip.top && y1 < clip.top) || (y0 >= clip.bottom && y1 >= clip.bottom) )
        return;
    if( dx < 0 ) {
        dx = -dx;
        xs = -1;
    }
    if( dy < 0 ) {
        dy = -dy;
        ys = -1;
    }
    major = dx >= dy ? dx : dy;
    minor = dx >= dy ? dy : dx;
    /* Clip in steps along the major axis. Step major (the last point)
     * is excluded even when it is inside the clip. */
    if( dx >= dy ) {
        first = xs > 0 ? clip.left - x0 : x0 - clip.right + 1;
        past = xs > 0 ? clip.right - x0 : x0 - clip.left + 1;
    } else {
        first = ys > 0 ? clip.top - y0 : y0 - clip.bottom + 1;
        past = ys > 0 ? clip.bottom - y0 : y0 - clip.top + 1;
    }
    if( first < 0 )
        first = 0;
    if( past > major )
        past = major;
    if( first >= past )
        return;

    bias = major;
#ifdef TIES_LEFT
    if( dx >= dy ? ys > 0 : xs > 0 )
#else
    if( ys > 0 )
#endif
        bias--;
    /* Keep the original line's rounding at the new start. After k
     * steps the minor coordinate has advanced by
     * floor((2*k*minor + bias) / (2*major)). The remainder gives
     * the phase for the next run. Only clipped starts need a divide. */
    if( first ) {
#ifdef TIES_LEFT
        typedef unsigned long long WIDE;    /* XP accepts coordinates up to 2^20 */
#else
        typedef unsigned long WIDE;         /* 16-bit driver, __U4M and __U4D */
#endif
        WIDE phase = (WIDE)first * (2 * minor) + bias;
        int advance = (int)(phase / (2 * major));
        bias = (int)(phase % (2 * major));
        x0 += xs * (dx >= dy ? first : advance);
        y0 += ys * (dx >= dy ? advance : first);
    }
    err = bias - 2 * (major - minor);
#ifdef LINE_RUNS
    /* along the major axis it is inside already */
    if( dx >= dy ? y0 >= clip.top && y1 >= clip.top && y0 < clip.bottom && y1 < clip.bottom
                 : x0 >= clip.left && x1 >= clip.left && x0 < clip.right && x1 < clip.right ) {
        left = past - first;
        run = err < 0 ? (2 * minor - 1 - err) / (2 * minor) : 0;
        err += 2 * minor * run;         /* what is left of a step to the side */
        if( ++run > left )
            run = left;
        if( dx >= dy ) {
            Box( xs > 0 ? x0 : x0 - run + 1, y0, xs > 0 ? x0 + run : x0 + 1, y0 + 1 );
            x0 += xs * run;
            y0 += ys;
        } else {
            Box( x0, ys > 0 ? y0 : y0 - run + 1, x0 + 1, ys > 0 ? y0 + run : y0 + 1 );
            y0 += ys * run;
            x0 += xs;
        }
        if( left > run )
            LINE_RUNS( x0, y0, xs, ys, dx >= dy, major, minor, err, left - run );
        return;
    }
#endif
    for( left = past - first; left > 0; left -= run ) {
        run = err < 0 ? (2 * minor - 1 - err) / (2 * minor) : 0;
        err += 2 * minor * (run + 1) - 2 * major;
        if( ++run > left )
            run = left;
        if( dx >= dy ) {
            Box( xs > 0 ? x0 : x0 - run + 1, y0, xs > 0 ? x0 + run : x0 + 1, y0 + 1 );
            x0 += xs * run;
            y0 += ys;
        } else {
            Box( x0, ys > 0 ? y0 : y0 - run + 1, x0 + 1, ys > 0 ? y0 + run : y0 + 1 );
            y0 += ys * run;
            x0 += xs;
        }
    }
}
