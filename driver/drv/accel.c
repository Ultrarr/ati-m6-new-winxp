/* GDI by the drawing engine: BitBlt's fills with a plain or a two-coloured
 * brush and copies inside the video memory, Output's lines one pixel wide,
 * rectangles and scan lines, all with any raster operation. Everything else
 * goes to the DIB engine, which draws with the CPU.
 *
 * The 32-bit half (hal/) uses the same engine. What it is to do is written
 * as packets, as there: into the command processor's ring once that half has
 * started it, behind what the other half has written; until then the CPU
 * writes the registers. Windows makes all these calls under one lock, so
 * they never overlap. Whoever finds the other as m6->owner sets the
 * registers it relies on.
 *
 * Registers from the headers of the MIT-licensed DRM and X.org drivers.
 * SPDX-License-Identifier: MIT */

#include "winhack.h"
#include <gdidefs.h>
#include <dibeng.h>

#include "minidrv.h"
#include "m6drv.h"

/* DIB_Brush8, 16 and 32. Microsoft's DIB engine differs from its header: it
 * sets one more flag, calls 5-6-5 brushes 20 bits deep, and leaves the pixels
 * of one from a monochrome bitmap out. */
#define BRUSH_BITS  78                  /* the pixels */
#define BRUSH_MONO  14                  /* 8 lines of a dword */
#define MS_BRUSH    0x80
#define MS_565      20
#define DeepAs( b ) ((b)[1] == (BYTE)wBpp || ((b)[1] == MS_565 && wBpp == 16))
#define TRANSPARENT_BK 1                /* DRAWMODE.bkMode */

/* the operation under way */
static DWORD    op_brush, op_src;       /* for DP_GUI_MASTER_CNTL */
static BYTE     op_rop;
static DWORD    op_colour[2], op_pat[2];    /* the second colour where a bit is set */

/* what is drawn on: the screen or a bitmap in video memory */
static int      to_w, to_h;
static BOOL     to_screen;
static DWORD    card;                   /* where the frame buffer is for the engine */
static DWORD    to_place, from_place;
DWORD           screen_place;     /* DST_PITCH_OFFSET, SRC_PITCH_OFFSET */

/* what the registers hold while the engine is ours */
static DWORD    now_bg, now_pat[2];
static WORD     now_kind;               /* what is in the brush: two colours, or now_px */
DWORD           now_cntl, now_fg, now_px[64];
DWORD           now_to, now_from;
WORD            now_dir;

/* for fast.asm, which has BitBlt's entry: the last operation, if it can be
 * done again there */
DWORD           fast_regs, fast_limit, fast_brush, fast_mask, fast_cntl, copy_cntl;
WORD            fast_kind, fast_rop, fast_px;
#define NOT_FAST    0xFFFF
BOOL WINAPI __loadds BitBltC( LPDIBENGINE lpDst, int dx, int dy, LPDIBENGINE lpSrc, int sx, int sy,
                              WORD w, WORD h, DWORD dwRop, BYTE FAR *lpBrush, LPDRAWMODE lpMode );
void __cdecl SendRegs( DWORD *from, DWORD *end );

/* The runs of a slanted line, for Runs in fast.asm. */
typedef struct {
    DWORD   at, left, rest, minus, plus, length, box, unit;
    long    back, next;
} RUNS;
WORD __cdecl Runs( RUNS *r, DWORD FAR *to, WORD step, WORD n );

#define CMD_SIZE    256                 /* packets not sent yet, dwords */
static DWORD    cmd[CMD_SIZE];
static WORD     cmds;
DWORD           ring_free;              /* dwords, at least */
WORD            fifo;                   /* entries for registers that are free, at least */
BOOL            bLost = FALSE;          /* the engine hangs: no more work for it */

#pragma code_seg( _TEXT )

/* the values of a register, or of two in a row */
#define WR( r, v )      (cmd[cmds] = (r) / 4, cmd[cmds + 1] = (v), cmds += 2)
#define WR2( r, v, w )  (cmd[cmds] = 1ul << 16 | (r) / 4, cmd[cmds + 1] = (v), cmd[cmds + 2] = (w), cmds += 3)

static void Lost( void )
{
    bLost = TRUE;
    cmds = 0;
}

#define FIFO        60                  /* entries to wait for at most; it has 64 */

/* Until so many registers can be written at once. */
static BOOL WaitFifo( WORD n )
{
    BYTE FAR *status = Regs() + R_RBBM_STATUS;
    long    i;

    for( i = 0; fifo < n; i++ ) {
        if( i > 2000000l ) {
            Lost();
            return( FALSE );
        }
        fifo = (WORD)Read32( status ) & (WORD)RBBM_FIFO_FREE;
    }
    return( TRUE );
}

/* The CPU writes the registers. */
static void SendByHand( void )
{
    BYTE FAR *regs = Regs();
    WORD    i = 0, left, r, room = 0;
    long    n;

    if( cmds <= FIFO ) {                /* more than the values */
        if( fifo < cmds && !WaitFifo( cmds ) )
            return;
        fifo -= cmds;
        SendRegs( cmd, cmd + cmds );
        return;
    }
    fifo = 0;
    while( i < cmds ) {
        r = ((WORD)cmd[i] & 0x1FFF) * 4;
        left = (WORD)(cmd[i++] >> 16) + 1;
        for( ; left; left--, r += 4 ) {
            for( n = 0; !room; n++ ) {
                if( n > 2000000l ) {
                    Lost();
                    return;
                }
                room = (WORD)Read32( regs + R_RBBM_STATUS ) & (WORD)RBBM_FIFO_FREE;
            }
            Write32( regs + r, cmd[i++] );
            room--;
        }
    }
}

/* what is in cmd to the engine */
static void Send( void )
{
    DWORD   at, need, pad;
    long    n;

    if( !cmds )
        return;
    m6->busy = 1;
    if( !m6->ring ) {
        SendByHand();
        cmds = 0;
        return;
    }
    at = m6->ring_at;
    pad = at + cmds < m6->ring ? 0 : m6->ring - at;     /* on from the start */
    need = pad + cmds;
    for( n = 0; ring_free <= need; n++ ) {
        if( n > 2000000l ) {
            Lost();
            return;
        }
        ring_free = Read32( Regs() + R_CP_RB_RPTR ) - at - 1 & m6->ring - 1;
    }
    ring_free -= need;
    if( pad ) {
        FillRing( (WORD)m6->ring_sel, at * 4, pad, 2ul << 30 );
        at = 0;
    }
    MoveFar32( (WORD)m6->ring_sel, at * 4, (WORD)((DWORD)(void FAR *)cmd >> 16), (WORD)cmd, cmds );
    m6->ring_at = at += cmds;
    cmds = 0;
    Write32( Regs() + R_CP_RB_WPTR, at );
}

/* before at most n dwords */
static void Room( WORD n )
{
    if( cmds + n > CMD_SIZE )
        Send();
}

/* DST_PITCH_OFFSET of a surface; its place is a multiple of 1 KB */
DWORD Place( DWORD at, WORD pitch )
{
    return( (DWORD)(pitch / M6_PITCH) << 22 | card + at >> 10 );
}

/* modes.c: a mode is set, and the registers can hold anything */
void EngineReset( void )
{
    BYTE FAR *regs = Regs();

    bLost = FALSE;
    m6->owner = OWNER_NONE;
    card = Read32( regs + R_MC_FB_LOCATION ) << 16;
    screen_place = Place( 0, (WORD)m6->pitch );
}

/* From the 32-bit half, or after a mode set */
static void TakeEngine( void )
{
    cmds = 0;
    ring_free = 0;
    fifo = 0;
    fast_regs = (DWORD)Regs();
    fast_limit = ((DWORD)wScreenX << 16 | wScreenY) + 0x80008000ul;
    fast_kind = NOT_FAST;
    copy_cntl = 0;
    if( m6->owner == OWNER_NONE ) {
        WR( R_SURFACE_CNTL, SURF_TRANSL_DIS );
        WR( R_RB3D_CNTL, 0 );
        WR( R_DP_WRITE_MASK, 0xFFFFFFFFul );
        WR( R_DEFAULT_SC_BOTTOM_RIGHT, 0x1FFF1FFFul );
        WR( R_SC_TOP_LEFT, 0 );
        WR( R_SC_BOTTOM_RIGHT, 0x1FFF1FFFul );
        WR( R_CLR_CMP_CNTL, 0 );
    } else {                            /* what the 3D engine has drawn must be in memory */
        WR( R_RB3D_DSTCACHE_CTLSTAT, DC_FLUSH_ALL );
        WR( R_RB3D_ZCACHE_CTLSTAT, ZC_FLUSH_ALL );
        WR( R_DSTCACHE_CTLSTAT, DC_FLUSH_ALL );
        WR( R_WAIT_UNTIL, WAIT_2D_IDLECLEAN | WAIT_3D_IDLECLEAN | WAIT_HOST_IDLECLEAN );
    }
    WR( R_BRUSH_Y_X, 0 );               /* brushes begin at the corner of the screen or bitmap */
    WR( R_DST_PITCH_OFFSET, now_to = screen_place );
    WR( R_SRC_PITCH_OFFSET, now_from = screen_place );
    WR2( R_DP_BRUSH_BKGD_CLR, now_bg = 0, now_fg = 0 );
    WR2( R_BRUSH_DATA0, now_pat[0] = 0, now_pat[1] = 0 );
    now_kind = 0;
    now_cntl = 0;                       /* not a possible one */
    now_dir = 0xFFFF;
    m6->owner = OWNER_GDI;
}

static void PlainColour( DWORD v )
{
    op_brush = GMC_BRUSH_SOLID;
    op_colour[1] = wBpp == 8 ? v & 0xFF : wBpp == 16 ? v & 0xFFFF : v;
}

/* A brush from a monochrome bitmap: the text colour where a bit is clear, the
 * background colour where it is set, from the left. */
static BOOL Mono( BYTE FAR *line, LPDRAWMODE lpMode )
{
    WORD    y, x;
    BYTE    bits, v;

    if( !lpMode )
        return( FALSE );
    for( y = 0; y < 8; y++, line += 4 ) {
        v = *line;
        bits = 0;
        for( x = 0; x < 8; x++, v >>= 1 )
            bits = bits << 1 | v & 1;
        ((BYTE *)op_pat)[y] = bits;
    }
    op_colour[0] = lpMode->TextColor;
    op_colour[1] = lpMode->bkColor;
    if( wBpp < 32 ) {
        op_colour[0] &= wBpp == 8 ? 0xFFul : 0xFFFFul;
        op_colour[1] &= wBpp == 8 ? 0xFFul : 0xFFFFul;
    }
    op_brush = GMC_BRUSH_8X8_MONO | GMC_LEFT_IS_BIT0;
    return( TRUE );
}

extern BOOL SameDwords( DWORD *a, DWORD FAR *b, WORD n );
#pragma aux SameDwords =    \
    ".386"                  \
    "cld"                   \
    "repe cmpsd"            \
    "sete   al"             \
    "cbw"                   \
    parm [si] [es di] [cx] value [ax] modify exact [ax cx si di];

/* Any 8 x 8 pixels. The same ones as before cost a comparison only. */
static void Pixels( BYTE FAR *px )
{
    DWORD FAR *p = (DWORD FAR *)px;
    WORD    i, n = wBpp * 2;

    op_brush = GMC_BRUSH_8X8_COLOR;
    if( now_kind == GMC_BRUSH_8X8_COLOR && SameDwords( now_px, p, n ) )
        return;
    now_kind = GMC_BRUSH_8X8_COLOR;
    cmd[cmds++] = (DWORD)(n - 1) << 16 | R_BRUSH_DATA0 / 4;
    for( i = 0; i < n; i++ )
        cmd[cmds++] = now_px[i] = p[i];
}

/* The next operation is with this brush. FALSE: not by the engine. */
static BOOL TakeBrush( BYTE FAR *lpBrush, LPDRAWMODE lpMode )
{
    WORD    style = *(WORD FAR *)(lpBrush + 2);

    if( !DeepAs( lpBrush ) || style == BS_HOLLOW ||
        (style == BS_HATCHED && lpMode && lpMode->bkMode == TRANSPARENT_BK) )
        return( FALSE );
    if( lpBrush[0] & COLORSOLID ) {
        PlainColour( *(DWORD FAR *)(lpBrush + BRUSH_BITS) );
        return( TRUE );
    }
    if( lpBrush[0] & MS_BRUSH && lpBrush[0] & PATTERNMONO )
        return( Mono( lpBrush + BRUSH_MONO, lpMode ) );
    Pixels( lpBrush + BRUSH_BITS );
    return( TRUE );
}

#define InVideo( p ) (IsDevBmp( p ) && (p)->deFlags & VRAM)

/* May the engine draw on this device now? Sets to_*. */
static BOOL Target( LPDIBENGINE lpDev )
{
    if( !wEnabled || bLost || lpDriverPDevice->deFlags & BUSY )
        return( FALSE );
    to_screen = lpDev == lpDriverPDevice;
    if( !to_screen && !InVideo( lpDev ) )
        return( FALSE );
    if( m6->owner != OWNER_GDI )
        TakeEngine();
    if( to_screen ) {
        to_w = wScreenX;
        to_h = wScreenY;
        to_place = screen_place;
    } else {
        to_w = lpDev->deWidth;
        to_h = lpDev->deHeight;
        to_place = ((DEVBMP FAR *)lpDev)->place;
    }
    return( TRUE );
}

/* May it copy this rectangle from there? Sets from_place. */
static BOOL Source( LPDIBENGINE lpDev, int x, int y, WORD w, WORD h )
{
    int     dw, dh;

    if( lpDev == lpDriverPDevice ) {
        dw = wScreenX;
        dh = wScreenY;
        from_place = screen_place;
    } else if( lpDev && InVideo( lpDev ) ) {
        dw = lpDev->deWidth;
        dh = lpDev->deHeight;
        from_place = ((DEVBMP FAR *)lpDev)->place;
    } else
        return( FALSE );
    return( x >= 0 && y >= 0 && x < dw && y < dh && w <= dw - x && h <= dh - y );
}

static void Begin( void )
{
    if( bSoftCursor && to_screen ) {
        WaitEngine();
        DIB_BeginAccess( lpDriverPDevice, 0, 0, wScreenX, wScreenY, CURSOREXCLUDE );
    }
}

/* The engine may have it. */
static void End( void )
{
    Send();
    if( bSoftCursor && to_screen ) {
        WaitEngine();
        DIB_EndAccess( lpDriverPDevice, CURSOREXCLUDE );
    }
}

static void Direction( WORD dir )
{
    if( dir != now_dir )
        WR( R_DP_CNTL, now_dir = dir );
}

/* the registers for op_*; 13 dwords at most */
static void Prepare( void )
{
    DWORD   v = GMC_PITCH_OFFSETS | GMC_CLR_CMP_DIS | GMC_WR_MSK_DIS | GMC_SRC_COLOR | op_brush | op_src |
                (DWORD)op_rop << 16 | (wBpp == 8 ? 2ul << 8 : wBpp == 16 ? 4ul << 8 : 6ul << 8);

    if( to_place != now_to )
        WR( R_DST_PITCH_OFFSET, now_to = to_place );
    if( v != now_cntl )
        WR( R_DP_GUI_MASTER_CNTL, now_cntl = v );
    if( op_brush == GMC_BRUSH_NONE || op_brush == GMC_BRUSH_8X8_COLOR )
        return;
    if( op_brush != GMC_BRUSH_SOLID ) {
        if( now_kind != 1 || op_pat[0] != now_pat[0] || op_pat[1] != now_pat[1] )
            WR2( R_BRUSH_DATA0, now_pat[0] = op_pat[0], now_pat[1] = op_pat[1] );
        now_kind = 1;
        if( op_colour[0] != now_bg )
            WR( R_DP_BRUSH_BKGD_CLR, now_bg = op_colour[0] );
    }
    if( op_colour[1] != now_fg )
        WR( R_DP_BRUSH_FRGD_CLR, now_fg = op_colour[1] );
}

BOOL WINAPI __loadds BitBltC( LPDIBENGINE lpDst, int dx, int dy, LPDIBENGINE lpSrc, int sx, int sy,
                             WORD w, WORD h, DWORD dwRop, BYTE FAR *lpBrush, LPDRAWMODE lpMode )
{
    BYTE    rop = (BYTE)(dwRop >> 16);
    WORD    dir = 3;

    if( dx < 0 || dy < 0 || (int)w <= 0 || (int)h <= 0 || !Target( lpDst ) ||
        dx >= to_w || dy >= to_h || w > to_w - dx || h > to_h - dy )
        goto engine;

    op_rop = rop;
    op_brush = GMC_BRUSH_NONE;
    op_src = 0;
    if( rop >> 4 != (rop & 15) && (!lpBrush || !TakeBrush( lpBrush, lpMode )) )
        goto engine;
    if( (rop >> 2 ^ rop) & 0x33 ) {
        if( !Source( lpSrc, sx, sy, w, h ) )
            goto engine;
        op_src = GMC_SRC_MEMORY;
        /* overlapping: from the end that is not overwritten first */
        if( lpSrc == lpDst && (dy > sy || (dy == sy && dx > sx)) ) {
            dir = 0;
            dx += w - 1;
            sx += w - 1;
            dy += h - 1;
            sy += h - 1;
        }
        if( lpSrc == lpDriverPDevice )
            to_screen = TRUE;           /* the pointer must not get into the copy */
    }

    Begin();
    Room( 27 );
    Prepare();
    Direction( dir );
    if( op_src ) {
        /* what the 2D engine has just drawn it can copy without a flush */
        if( from_place != now_from )
            WR( R_SRC_PITCH_OFFSET, now_from = from_place );
        WR( R_SRC_Y_X, (DWORD)(WORD)sy << 16 | (WORD)sx );
    }
    WR2( R_DST_Y_X, (DWORD)(WORD)dy << 16 | (WORD)dx, (DWORD)h << 16 | w );     /* starts it */
    fast_kind = NOT_FAST;
    if( lpDst == lpDriverPDevice ) {
        if( op_src ) {
            if( rop == 0xCC )
                copy_cntl = now_cntl;
        } else if( op_brush == GMC_BRUSH_NONE )
            fast_kind = 0;
        else if( op_brush == GMC_BRUSH_SOLID )
            fast_kind = 1;
        else if( op_brush == GMC_BRUSH_8X8_COLOR && *(WORD FAR *)(lpBrush + 2) != BS_HATCHED )
            fast_kind = 2;
        if( fast_kind != NOT_FAST ) {
            fast_rop = rop;
            fast_cntl = now_cntl;
            if( lpBrush )
                fast_brush = *(DWORD FAR *)lpBrush;
            fast_mask = wBpp == 8 ? 0xFFul : wBpp == 16 ? 0xFFFFul : 0xFFFFFFFFul;
            fast_px = wBpp * 2;
        }
    }
    End();
    return( TRUE );

engine:
    WaitEngine();                       /* for bitmaps in video memory */
    return( DIB_BitBlt( lpDst, dx, dy, lpSrc, sx, sy, w, h, dwRop, lpBrush, lpMode ) );
}

typedef struct { int x, y; } PIXEL;     /* gdidefs.h has other names in POINT */

/* raster operations of a pen or brush (R2_BLACK - 1 and on) in BitBlt's form */
static const BYTE rop2[16] = { 0x00, 0x05, 0x0A, 0x0F, 0x50, 0x55, 0x5A, 0x5F, 0xA0, 0xA5, 0xAA, 0xAF, 0xF0, 0xF5, 0xFA, 0xFF };
#define COPY        0xF0

static RECT clip;                       /* of the figure, on the screen */

/* a rectangle of the figure, after Prepare and Direction */
static void Box( int l, int t, int r, int b )
{
    if( l < clip.left )
        l = clip.left;
    if( t < clip.top )
        t = clip.top;
    if( r > clip.right )
        r = clip.right;
    if( b > clip.bottom )
        b = clip.bottom;
    if( l >= r || t >= b )
        return;
    Room( 3 );
    WR2( R_DST_Y_X, (DWORD)(WORD)t << 16 | (WORD)l, (DWORD)(b - t) << 16 | (WORD)(r - l) );
}

/* A slanted line from its second run on, inside the clip. */
static void LineRuns( int x, int y, int xs, int ys, BOOL flat, WORD major, WORD minor, int rest, WORD left )
{
    static RUNS r;                      /* the stack is in another segment */
    WORD    n;
    long    side = flat ? ys * 0x10000l : (long)xs;
    BOOL    back = (flat ? xs : ys) < 0;

    r.unit = flat ? 1 : 0x10000ul;
    r.length = major / minor;
    r.box = flat ? 0x10000ul | r.length : r.length << 16 | 1;
    r.minus = 2 * (major % minor);
    r.plus = 2 * minor;
    r.rest = rest;
    r.left = left;
    r.back = back;
    r.at = (DWORD)(WORD)y << 16 | (WORD)x;
    r.next = flat ? 0x10000l : 1;
    if( back ) {
        r.at += 0x10001ul;
        r.next += side;
    } else
        r.next = side - r.next;
    if( !m6->ring )
        Send();
    while( r.left ) {
        if( m6->ring ) {
            Room( 3 * 32 );
            n = Runs( &r, cmd + cmds + 1, 12, 32 );
            cmds += n * 3;
        } else {
            if( fifo < 2 && !WaitFifo( 2 ) )
                return;
            n = Runs( &r, (DWORD FAR *)(Regs() + R_DST_Y_X), 0, fifo / 2 );
            fifo -= n * 2;
        }
    }
}
#define LINE_RUNS   LineRuns

#include "line.h"

#define FAR_OFF     4095                /* Line's sums are below 4 * major, even for opposite endpoints */

/* TRUE: drawn */
static BOOL Figure( LPDIBENGINE lpDev, WORD style, int n, PIXEL FAR *p, DIB_Pen FAR *pen, BYTE FAR *lpBrush,
                    LPDRAWMODE lpMode, LPRECT lpClip )
{
    BYTE    rop = rop2[(lpMode->Rop2 - 1) & 15];
    BOOL    outline = pen && pen->dpPenStyle != LS_NOLINE;
    int     i, l, t, r, b;
    DWORD   in, v;

    if( style != OS_POLYLINE && style != OS_RECTANGLE && style != OS_SCANLINES )
        return( FALSE );
    if( style != OS_SCANLINES && outline && pen->dpPenStyle != LS_SOLID )
        return( FALSE );
    if( style == OS_POLYLINE && !outline )
        return( FALSE );
    /* one pixel high or wide: the DIB engine passes over some of them twice, which e.g. NOT shows */
    if( style == OS_RECTANGLE && outline && (n < 2 || p[1].x - p[0].x < 2 || p[1].y - p[0].y < 2) )
        return( FALSE );
    for( i = 0; i < n; i++ )
        if( p[i].x < -FAR_OFF || p[i].x > FAR_OFF || p[i].y < -FAR_OFF || p[i].y > FAR_OFF )
            return( FALSE );
    if( !Target( lpDev ) )
        return( FALSE );

    clip.left = clip.top = 0;
    clip.right = to_w;
    clip.bottom = to_h;
    if( lpClip ) {
        if( lpClip->left > 0 )
            clip.left = lpClip->left;
        if( lpClip->top > 0 )
            clip.top = lpClip->top;
        if( lpClip->right < clip.right )
            clip.right = lpClip->right;
        if( lpClip->bottom < clip.bottom )
            clip.bottom = lpClip->bottom;
        if( clip.left >= clip.right || clip.top >= clip.bottom )
            return( TRUE );
    }

    op_src = 0;
    op_rop = rop;
    if( style == OS_POLYLINE ) {
        PlainColour( pen->dpPenColor );
        Begin();
        Room( 15 );
        Prepare();
        Direction( 3 );
        for( i = 1; i < n; i++ )
            Line( p[i - 1].x, p[i - 1].y, p[i].x, p[i].y );
        End();
        return( TRUE );
    }

    if( lpBrush && *(WORD FAR *)(lpBrush + 2) == BS_HOLLOW )
        lpBrush = NULL;
    if( lpBrush && !TakeBrush( lpBrush, lpMode ) )
        return( FALSE );
    if( style == OS_SCANLINES ) {       /* the first point has y, the others a start and an end */
        if( !lpBrush )
            return( FALSE );
        Begin();
        Room( 15 );
        Prepare();
        Direction( 3 );
        for( i = 1; i < n; i++ )
            Box( p[i].x, p[0].y, p[i].y, p[0].y + 1 );
        End();
        return( TRUE );
    }

    if( n < 2 )
        return( FALSE );
    l = p[0].x;
    t = p[0].y;
    r = p[1].x;
    b = p[1].y;
    if( l >= r || t >= b )
        return( FALSE );
    if( !outline ) {                    /* without a pen GDI's rectangle is smaller */
        r--;
        b--;
        if( !lpBrush )
            return( TRUE );
    }
    Begin();
    Room( 64 );
    Direction( 3 );
    if( outline && lpBrush && rop == COPY && (DWORD)(r - l) * (b - t) <= 8192 ) {
        /* a small one is quicker as two boxes, the inner one on top */
        v = op_colour[1];
        in = op_brush;
        PlainColour( pen->dpPenColor );
        Prepare();
        Box( l, t, r, b );
        op_brush = in;
        op_colour[1] = v;
        Prepare();
        Box( l + 1, t + 1, r - 1, b - 1 );
        End();
        return( TRUE );
    }
    if( lpBrush ) {
        Prepare();
        if( outline )
            Box( l + 1, t + 1, r - 1, b - 1 );
        else
            Box( l, t, r, b );
    }
    if( outline ) {
        PlainColour( pen->dpPenColor );
        Prepare();
        Box( l, t, r, t + 1 );
        if( b - t > 1 )
            Box( l, b - 1, r, b );
        Box( l, t + 1, l + 1, b - 1 );
        if( r - l > 1 )
            Box( r - 1, t + 1, r, b - 1 );
    }
    End();
    return( TRUE );
}

WORD WINAPI __loadds Output( LPDIBENGINE lpDev, WORD style, WORD n, LPPOINT lpPoints, LPPPEN lpPen,
                             LPPBRUSH lpBrush, LPDRAWMODE lpMode, LPRECT lpClip )
{
    if( lpPoints && lpMode &&
        Figure( lpDev, style, (int)n, (PIXEL FAR *)lpPoints, lpPen, lpBrush, lpMode, lpClip ) )
        return( 1 );
    WaitEngine();
    return( DIB_Output( lpDev, style, n, lpPoints, lpPen, lpBrush, lpMode, lpClip ) );
}
