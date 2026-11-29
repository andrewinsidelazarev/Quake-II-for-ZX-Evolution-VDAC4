/*
 * =====================================================================================================
 * vid_esp.c — «видео» Quake 2 на ESP (у id — win32/vid_dll.c; образец — measure/vid_q2m.c).
 * =====================================================================================================
 *
 * У id рендер — отдельная библиотека (ref_soft.dll, ref_gl.dll), её выбирает cvar vid_ref. Здесь рендер
 * один — ref_esp (программный рендер id без рисования, многоугольники уходят командами в ядро Tang) —
 * и собран в этот же модуль: GetRefAPI — его обычная функция. Окна нет; картинку выводит ядро Tang по
 * HDMI.
 *
 * Режимы — как у id, плюс 10 (640×360), 11 (320×180) и 12 (424×240 — 16:9 «бомж-3D», вывод ×3 в 720p).
 */
#include "q2esp.h"
#include "../../port/client/client.h"

viddef_t    viddef;
refexport_t re;

cvar_t *vid_ref;
cvar_t *vid_fullscreen;
cvar_t *vid_gamma;

refexport_t GetRefAPI (refimport_t rimp);

#define MAXPRINTMSG 4096

void VID_Printf (int print_level, char *fmt, ...)
{
	va_list argptr;
	char    msg[MAXPRINTMSG];

	va_start (argptr, fmt);
	vsnprintf (msg, sizeof(msg), fmt, argptr);
	va_end (argptr);
	if (print_level == PRINT_ALL)
		Com_Printf ("%s", msg);
	else
		Com_DPrintf ("%s", msg);
}

void VID_Error (int err_level, char *fmt, ...)
{
	va_list argptr;
	char    msg[MAXPRINTMSG];

	va_start (argptr, fmt);
	vsnprintf (msg, sizeof(msg), fmt, argptr);
	va_end (argptr);
	Com_Error (err_level, "%s", msg);
}

void VID_NewWindow (int width, int height)
{
	viddef.width = width;
	viddef.height = height;
}

static const struct { int width, height; } vid_modes[] =
{
	{ 320, 240 }, { 400, 300 }, { 512, 384 }, { 640, 480 }, { 800, 600 },
	{ 960, 720 }, { 1024, 768 }, { 1152, 864 }, { 1280, 960 }, { 1600, 1200 },
	{ 640, 360 }, { 320, 180 }, { 424, 240 }
};

qboolean VID_GetModeInfo (int *width, int *height, int mode)
{
	if (mode < 0 || mode >= (int)(sizeof(vid_modes) / sizeof(vid_modes[0])))
		return false;
	*width = vid_modes[mode].width;
	*height = vid_modes[mode].height;
	return true;
}

/*
 * МЕНЮ «VIDEO» (29.11.2026)
 *   У id оно выбирает библиотеку рендера и режим экрана (win32/vid_menu.c) — здесь выбирать нечего, и меню было
 *   пустым: ничего не рисовало и не брало ни одной клавиши, даже Esc. На плате это выглядело зависанием: Enter на
 *   пункте VIDEO — главное меню пропадает, кадр стоит (игра на паузе), выйти нельзя (журналы board_log_game3, 4,
 *   card1: Enter, три «вниз», Enter — и дальше клавиши идут в пустоту).
 *   Теперь — обычное меню id (qmenu.c): ползунок размера экрана (viewsize, как у id), строка о режиме и «назад»;
 *   Esc — назад в главное меню. Яркости (vid_gamma) нет: палитра уходит в ядро один раз, в SETUP (bz_front.c).
 */
#include "../../port/client/qmenu.h"

void M_PopMenu (void);              /* client/menu.c */

static menuframework_s vm_menu;
static menuslider_s    vm_size;
static menuseparator_s vm_mode;
static menuaction_s    vm_back;
static char            vm_mode_text[40];

static void vm_size_changed (void *s)
{
	Cvar_SetValue ("viewsize", ((menuslider_s *)s)->curvalue * 10);
}

static void vm_back_chosen (void *unused)
{
	(void)unused;
	M_PopMenu ();
}

void VID_MenuInit (void)
{
	cvar_t *size = Cvar_Get ("viewsize", "100", CVAR_ARCHIVE);

	memset (&vm_menu, 0, sizeof(vm_menu));
	vm_menu.x = (int)(viddef.width * 0.50f);
	vm_menu.nitems = 0;

	vm_size.generic.type = MTYPE_SLIDER;
	vm_size.generic.x = 0;
	vm_size.generic.y = 0;
	vm_size.generic.name = "screen size";
	vm_size.generic.callback = vm_size_changed;
	vm_size.minvalue = 4;
	vm_size.maxvalue = 10;
	vm_size.curvalue = size->value / 10;

	snprintf (vm_mode_text, sizeof(vm_mode_text), "%dx%d, HDMI 720p", viddef.width, viddef.height);
	vm_mode.generic.type = MTYPE_SEPARATOR;
	vm_mode.generic.x = 0;
	vm_mode.generic.y = 20;
	vm_mode.generic.name = vm_mode_text;

	vm_back.generic.type = MTYPE_ACTION;
	vm_back.generic.x = 0;
	vm_back.generic.y = 40;
	vm_back.generic.name = "back";
	vm_back.generic.callback = vm_back_chosen;

	Menu_AddItem (&vm_menu, &vm_size);
	Menu_AddItem (&vm_menu, &vm_mode);
	Menu_AddItem (&vm_menu, &vm_back);
	Menu_Center (&vm_menu);
	vm_menu.x -= 8;
}

void VID_MenuDraw (void)
{
	int w, h;

	re.DrawGetPicSize (&w, &h, "m_banner_video");
	re.DrawPic (viddef.width / 2 - w / 2, viddef.height / 2 - 110, "m_banner_video");
	Menu_AdjustCursor (&vm_menu, 1);
	Menu_Draw (&vm_menu);
}

const char *VID_MenuKey (int k)
{
	static const char *sound = "misc/menu1.wav";

	switch (k)
	{
	case K_ESCAPE:
		M_PopMenu ();
		return NULL;
	case K_KP_UPARROW:
	case K_UPARROW:
		vm_menu.cursor--;
		Menu_AdjustCursor (&vm_menu, -1);
		break;
	case K_KP_DOWNARROW:
	case K_DOWNARROW:
		vm_menu.cursor++;
		Menu_AdjustCursor (&vm_menu, 1);
		break;
	case K_KP_LEFTARROW:
	case K_LEFTARROW:
		Menu_SlideItem (&vm_menu, -1);
		break;
	case K_KP_RIGHTARROW:
	case K_RIGHTARROW:
		Menu_SlideItem (&vm_menu, 1);
		break;
	case K_KP_ENTER:
	case K_ENTER:
		Menu_SelectItem (&vm_menu);
		break;
	}
	return sound;
}

void VID_Init (void)
{
	refimport_t ri;

	vid_ref = Cvar_Get ("vid_ref", "esp", CVAR_NOSET);
	vid_fullscreen = Cvar_Get ("vid_fullscreen", "0", CVAR_ARCHIVE);
	vid_gamma = Cvar_Get ("vid_gamma", "1", CVAR_ARCHIVE);
	viddef.width = 424;
	viddef.height = 240;

	ri.Cmd_AddCommand = Cmd_AddCommand;
	ri.Cmd_RemoveCommand = Cmd_RemoveCommand;
	ri.Cmd_Argc = Cmd_Argc;
	ri.Cmd_Argv = Cmd_Argv;
	ri.Cmd_ExecuteText = Cbuf_ExecuteText;
	ri.Con_Printf = VID_Printf;
	ri.Sys_Error = VID_Error;
	ri.FS_LoadFile = FS_LoadFile;
	ri.FS_FreeFile = FS_FreeFile;
	ri.FS_Gamedir = FS_Gamedir;
	ri.Cvar_Get = Cvar_Get;
	ri.Cvar_Set = Cvar_Set;
	ri.Cvar_SetValue = Cvar_SetValue;
	ri.Vid_GetModeInfo = VID_GetModeInfo;
	ri.Vid_MenuInit = VID_MenuInit;
	ri.Vid_NewWindow = VID_NewWindow;
	ri.LoadingProgress = SCR_LoadingWorldProgress;	// полоса загрузки (cl_scrn.c)

	re = GetRefAPI (ri);
	if (re.api_version != API_VERSION)
		Com_Error (ERR_FATAL, "ref_esp: api_version %d instead of %d", re.api_version, API_VERSION);
	if (re.Init (NULL, NULL) == -1)
		Com_Error (ERR_FATAL, "ref_esp: R_Init failed");
	cls.disable_screen = 0;
}

void VID_Shutdown (void)
{
	if (re.Shutdown)
		re.Shutdown ();
	memset (&re, 0, sizeof(re));
}

void VID_CheckChanges (void)
{
}
