/*****************************************************************************

Copyright (c) 2022-2024 Jaroslav Hensl <emulator@emulace.cz>

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

*****************************************************************************/

/* Escape and ExtEscape: only what DirectDraw and OPENGL32 ask; the rest
 * goes to the DIB engine. */

#include "winhack.h"
#include <gdidefs.h>
#include <dibeng.h>
#include "minidrv.h"
#include "ddrawi.h"
#include "m6drv.h"

#define QUERYESCSUPPORT         8
#ifndef DCICOMMAND
#define DCICOMMAND              0x0C03
#endif
#define DDCREATEDRIVEROBJECT    10
#define DDGET32BITDRIVERNAME    11
#define DDNEWCALLBACKFNS        12
#define DDVERSIONINFO           13

/* OPENGL32 looks up the name in the registry, under OpenGLdrivers. */
#define OPENGL_GETINFO          0x1101
typedef struct {
    DWORD   interface;          /* 2: a client driver of Windows 9x */
    DWORD   version;            /* of the driver */
    char    name[12];
} glinfo_t;

extern DWORD DDHinstance( void );

#pragma code_seg( _INIT )

static const glinfo_t glinfo = { 2, 1, "ATIM6GL" };

LONG WINAPI __loadds Control( LPVOID lpDevice, UINT function, LPVOID lpInput, LPVOID lpOutput )
{
    if( function == QUERYESCSUPPORT && *(LPWORD)lpInput == DCICOMMAND )
        return( DD_HAL_VERSION );

    if( function == QUERYESCSUPPORT && *(LPWORD)lpInput == OPENGL_GETINFO )
        return( 1 );

    if( function == OPENGL_GETINFO && lpOutput ) {
        *(glinfo_t FAR *)lpOutput = glinfo;
        return( 1 );
    }

    if( function == DCICOMMAND && lpInput ) {
        DCICMD_t FAR *cmd = lpInput;

        if( cmd->dwVersion == DD_VERSION ) {
            switch( cmd->dwCommand ) {
            case DDCREATEDRIVEROBJECT:
                if( !DDCreateDriverObject( 0 ) )
                    return( 0 );
                *(DWORD FAR *)lpOutput = DDHinstance();
                return( 1 );
            case DDGET32BITDRIVERNAME:
                return( DDGet32BitDriverName( lpOutput ) );
            case DDNEWCALLBACKFNS:
                return( DDNewCallbackFns( cmd ) );
            case DDVERSIONINFO:
                DDGetVersion( lpOutput );
                return( 1 );
            }
            return( 0 );
        }
    }
    return( DIB_Control( lpDevice, function, lpInput, lpOutput ) );
}
