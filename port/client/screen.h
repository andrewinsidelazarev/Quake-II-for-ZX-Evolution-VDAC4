/*
Copyright (C) 1997-2001 Id Software, Inc.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// screen.h

void	SCR_Init (void);

void	SCR_UpdateScreen (void);

void	SCR_SizeUp (void);
void	SCR_SizeDown (void);
void	SCR_CenterPrint (char *str);
void	SCR_BeginLoadingPlaque (void);
void	SCR_EndLoadingPlaque (void);

// порт VDAC4 (26.11.2026): полоса загрузки под надписью LOADING — этапы (cl_scrn.c)
#define SCR_HAS_LOADBAR 1	// measure/vid_q2m.c собирается и с исходниками id, где полосы нет
enum { LS_MAP, LS_SOUNDS, LS_WORLD, LS_MODELS, LS_REST, LS_N };
extern struct cvar_s	*scr_loadbar;
extern struct cvar_s	*scr_title;	// порт VDAC4: стартовый экран (cl_scrn.c)
void	SCR_LoadingProgress (int stage, int done, int total);
void	SCR_TitleBegin (void);		// порт VDAC4: стартовый экран (scr_title) — конец CL_Init
void	SCR_TitleReady (void);		// можно рисовать стартовый экран (ESP: после области уровня)
void	SCR_TitleEnd (void);		// снять стартовый экран (CL_Drop: загрузка сорвалась)
void	SCR_LoadingWorldProgress (int done, int total);

void	SCR_DebugGraph (float value, int color);

void	SCR_TouchPics (void);

void	SCR_RunConsole (void);

extern	float		scr_con_current;
extern	float		scr_conlines;		// lines of console to display

extern	int			sb_lines;

extern	cvar_t		*scr_viewsize;
extern	cvar_t		*crosshair;

extern	vrect_t		scr_vrect;		// position of render window

extern	char		crosshair_pic[MAX_QPATH];
extern	int			crosshair_width, crosshair_height;

void SCR_AddDirtyPoint (int x, int y);
void SCR_DirtyScreen (void);

//
// scr_cin.c
//
void SCR_PlayCinematic (char *name);
qboolean SCR_DrawCinematic (void);
void SCR_RunCinematic (void);
void SCR_StopCinematic (void);
void SCR_FinishCinematic (void);

