/*
 * =====================================================================================================
 * in_esp.c — ввод Quake 2 на ESP: клавиатура PS/2, мышь и джойстик Kempston Evo (у id — win32/in_win.c).
 * =====================================================================================================
 *
 * ОТКУДА ПРИХОДИТ ВВОД (28.11.2026, пользователь: «Дема уже бегает. Но нужно делать игру»)
 *   Своих функций клавиатуры и мыши у прошивки ESP нет. Их читает программа Z80 — свой запускатель Q2
 *   (launcher/esp_app.asm: общий «ESP App SPG» плюс опрос ввода, как у DOOM VDAC4) — и раз в несколько
 *   миллисекунд шлёт команду 0x75:
 *     [джойстик Kempston, кнопки мыши, X мыши, Y мыши, байты очереди PS/2 …]
 *   — джойстик: биты 0 вправо, 1 влево, 2 вниз, 3 вверх, 4 огонь (1 — нажато);
 *   — кнопки мыши (#FADF): бит 0 левая, 1 правая, 2 средняя, нажатая — 0; биты 7…4 — счётчик колеса;
 *   — X (#FBDF, растёт вправо) и Y (#FFDF, растёт вверх) — счётчики по модулю 256: разность с прошлым
 *     пакетом считаем здесь, и пропавший пакет движения не теряет. Все три #FF — мыши нет;
 *   — байты PS/2 (набор 2, очередь контроллера AVR Evo) — как есть: E0 — расширенная клавиша, F0 —
 *     отпускание, #FF — очередь переполнилась (отпускания могли пропасть — отпускаем всё).
 *   Команду принимает прошивка в своей задаче (q2_app.c, command) — сюда она попадает IN_EvoCommand под
 *   замком; игра забирает накопленное в Sys_SendKeyEvents (IN_EvoKeys) и IN_Move.
 *
 * КЛАВИШИ
 *   Скан-код → номер клавиши Quake 2 (client/keys.h: буквы — строчные ASCII, остальное — K_*). Пакетов
 *   нет дольше IN_STALE_MS (Z80 занят: читает карту) — все клавиши и кнопки отпускаются, чтобы игрок не
 *   бежал сам. Привязки — default.cfg id; если своего config.cfg нет (на ESP он пока не сохраняется),
 *   поверх — раскладка Evo (IN_EvoBinds): W/A/S/D — ход, обзор мышью, колесо — смена оружия, джойстик.
 *
 * МЫШЬ
 *   Как IN_MouseMove у id; счётчики AVR — 4 на мм (разрешение PS/2 по умолчанию), это грубо против мыши
 *   Windows, поэтому они умножаются на in_evo_mscale (по умолчанию 4 — как мышь 400 dpi у id).
 */
#include "q2esp.h"
#include "../../port/client/client.h"

#define IN_STALE_MS 500u          /* пакетов ввода нет дольше — всё отпустить */
#define IN_RING     256u          /* байтов PS/2 в очереди (индексы — uint8_t, по кругу) */

cvar_t *in_joystick;
static cvar_t *in_mouse, *m_filter, *in_evo_mscale;
static qboolean mlooking;

/* --- принято от Z80 (под in_lock) --- */
static void     *in_lock;
static uint8_t   ps2_ring[IN_RING], ps2_head, ps2_tail;
static int       ps2_lost;
static uint32_t  keys_time;       /* millis последнего пакета */
static uint8_t   joy_state;
static uint8_t   m_x, m_y, m_wheel, m_buttons;
static int       m_sync;          /* 0 — следующий пакет только задаёт отсчёт */
static int32_t   m_dx, m_dy, m_dwheel;
static uint32_t  in_packets;      /* для журнала: пакетов с прошлого отчёта */
static uint8_t   log_raw[4];      /* для журнала: начало последнего пакета, как пришло */

/* Прошивка создаёт замок до того, как Z80 пришлёт первый пакет (q2_app.c, start). */
void IN_EvoOpen (void)
{
	if (!in_lock)
		in_lock = q2_core->mutex_create ();
	ps2_head = ps2_tail = 0;
	ps2_lost = 0;
	m_sync = 0;
	m_dx = m_dy = m_dwheel = 0;
	keys_time = q2_core->millis () - IN_STALE_MS - 1u;
}

/* Мышь из пакета: p — кнопки, X, Y. Под in_lock. */
static void mouse_packet (const uint8_t *p, int stale)
{
	if (p[0] == 0xFF && p[1] == 0xFF && p[2] == 0xFF)
	{
		m_sync = 0;               /* мыши нет или AVR её заново заводит — без скачка */
		m_buttons = 0;
		return;
	}
	if (m_sync && !stale)
	{
		m_dx += (int8_t)(uint8_t)(p[1] - m_x);
		m_dy += (int8_t)(uint8_t)(p[2] - m_y);
		m_dwheel += (int8_t)(uint8_t)((p[0] & 0xF0) - (m_wheel & 0xF0)) >> 4;   /* 4 бита со знаком */
	}
	m_x = p[1];
	m_y = p[2];
	m_wheel = p[0];
	m_sync = 1;
	m_buttons = (uint8_t)(~p[0] & 7);
}

/* Команда 0x75 от Z80 (q2_app.c, command; задача прошивки). 1 — пакет принят. */
int IN_EvoCommand (const uint8_t *p, unsigned n)
{
	uint32_t now;
	unsigned i;

	if (!in_lock || n < 4)
		return 0;
	q2_core->mutex_lock (in_lock);
	now = q2_core->millis ();
	joy_state = p[0] & 31;
	memcpy (log_raw, p, 4);
	mouse_packet (p + 1, now - keys_time > IN_STALE_MS);
	keys_time = now;
	for (i = 4; i < n; i++)
	{
		if ((uint8_t)(ps2_head + 1) == ps2_tail)
		{
			ps2_lost = 1;
			break;
		}
		ps2_ring[ps2_head++] = p[i];
	}
	in_packets++;
	q2_core->mutex_unlock (in_lock);
	return 1;
}

/* ------------------------------------------------------------------------- скан-коды PS/2 → Quake 2 */

/* Набор 2 без префикса. 0 — клавиша игре не нужна (Caps Lock, Num Lock, Scroll Lock). */
static const uint8_t ps2_keys[0x84] = {
	[0x01] = K_F9,  [0x03] = K_F5,  [0x04] = K_F3,  [0x05] = K_F1,  [0x06] = K_F2,  [0x07] = K_F12,
	[0x09] = K_F10, [0x0A] = K_F8,  [0x0B] = K_F6,  [0x0C] = K_F4,  [0x0D] = K_TAB, [0x0E] = '`',
	[0x11] = K_ALT, [0x12] = K_SHIFT, [0x14] = K_CTRL, [0x15] = 'q', [0x16] = '1',
	[0x1A] = 'z', [0x1B] = 's', [0x1C] = 'a', [0x1D] = 'w', [0x1E] = '2',
	[0x21] = 'c', [0x22] = 'x', [0x23] = 'd', [0x24] = 'e', [0x25] = '4', [0x26] = '3',
	[0x29] = K_SPACE, [0x2A] = 'v', [0x2B] = 'f', [0x2C] = 't', [0x2D] = 'r', [0x2E] = '5',
	[0x31] = 'n', [0x32] = 'b', [0x33] = 'h', [0x34] = 'g', [0x35] = 'y', [0x36] = '6',
	[0x3A] = 'm', [0x3B] = 'j', [0x3C] = 'u', [0x3D] = '7', [0x3E] = '8',
	[0x41] = ',', [0x42] = 'k', [0x43] = 'i', [0x44] = 'o', [0x45] = '0', [0x46] = '9',
	[0x49] = '.', [0x4A] = '/', [0x4B] = 'l', [0x4C] = ';', [0x4D] = 'p', [0x4E] = '-',
	[0x52] = '\'', [0x54] = '[', [0x55] = '=', [0x59] = K_SHIFT, [0x5A] = K_ENTER, [0x5B] = ']',
	[0x5D] = '\\', [0x66] = K_BACKSPACE,
	[0x69] = K_KP_END, [0x6B] = K_KP_LEFTARROW, [0x6C] = K_KP_HOME, [0x70] = K_KP_INS, [0x71] = K_KP_DEL,
	[0x72] = K_KP_DOWNARROW, [0x73] = K_KP_5, [0x74] = K_KP_RIGHTARROW, [0x75] = K_KP_UPARROW,
	[0x76] = K_ESCAPE, [0x78] = K_F11, [0x79] = K_KP_PLUS, [0x7A] = K_KP_PGDN, [0x7B] = K_KP_MINUS,
	[0x7C] = '*', [0x7D] = K_KP_PGUP, [0x83] = K_F7,
};

/* После E0. «E0 12», «E0 59» — ложные Shift клавиатуры при Num Lock, «E0 7C» — Print Screen: мимо. */
static int ps2_extended (uint8_t code)
{
	switch (code)
	{
	case 0x11: return K_ALT;
	case 0x14: return K_CTRL;
	case 0x4A: return K_KP_SLASH;
	case 0x5A: return K_KP_ENTER;
	case 0x69: return K_END;
	case 0x6B: return K_LEFTARROW;
	case 0x6C: return K_HOME;
	case 0x70: return K_INS;
	case 0x71: return K_DEL;
	case 0x72: return K_DOWNARROW;
	case 0x74: return K_RIGHTARROW;
	case 0x75: return K_UPARROW;
	case 0x7A: return K_PGDN;
	case 0x7D: return K_PGUP;
	default:   return 0;
	}
}

static int     ps2_break, ps2_ext, ps2_skip;
static uint8_t ps2_held[2][0x84];      /* клавиша Quake 2, нажатая этим кодом (0 — отпущен) */
static uint8_t joy_old, mbtn_old;

/* Для журнала (IN_EvoLog, 28.11.2026: на плате демо встало на паузу без нажатий): нажатия с прошлого
 * отчёта, последние из них, байты PS/2 и последний пакет как пришёл. */
static unsigned log_downs, log_bytes;
static uint8_t  log_last[6];

static void key (int k, qboolean down)
{
	if (down)
	{
		memmove (log_last + 1, log_last, sizeof(log_last) - 1);
		log_last[0] = (uint8_t)k;
		log_downs++;
	}
	Key_Event (k, down, (unsigned)Sys_Milliseconds ());
}

/* Отпустить всё нажатое: клавиши, кнопки мыши, джойстик. */
static void release_all (void)
{
	unsigned e, c;

	for (e = 0; e < 2; e++)
		for (c = 0; c < 0x84; c++)
			if (ps2_held[e][c])
			{
				key (ps2_held[e][c], false);
				ps2_held[e][c] = 0;
			}
	ps2_break = ps2_ext = ps2_skip = 0;
	for (c = 0; c < 3; c++)
		if (mbtn_old & (1u << c))
			key (K_MOUSE1 + (int)c, false);
	mbtn_old = 0;
	for (c = 0; c < 5; c++)
		if (joy_old & (1u << c))
			key (c < 4 ? K_AUX1 + (int)c : K_JOY1, false);
	joy_old = 0;
}

static void ps2_byte (uint8_t code)
{
	int e, up, k;

	if (ps2_skip)               /* Pause: E1 14 77 E1 F0 14 F0 77 — AVR его обычно не пишет */
	{
		ps2_skip--;
		return;
	}
	if (code == 0xFF)
	{
		release_all ();
		return;
	}
	if (code == 0xE1)
	{
		ps2_skip = 7;
		key (K_PAUSE, true);
		key (K_PAUSE, false);
		return;
	}
	if (code == 0xE0)
	{
		ps2_ext = 1;            /* E0 приходит раньше F0 */
		return;
	}
	if (code == 0xF0)
	{
		ps2_break = 1;
		return;
	}
	e = ps2_ext;
	up = ps2_break;
	ps2_ext = ps2_break = 0;    /* код клавиши съедает префиксы */
	if (code >= 0x84)
		return;
	k = e ? ps2_extended (code) : ps2_keys[code];
	if (!k)
		return;
	if (up)
	{
		if (ps2_held[e][code])
		{
			key (ps2_held[e][code], false);
			ps2_held[e][code] = 0;
		}
		return;
	}
	ps2_held[e][code] = (uint8_t)k;  /* автоповтор PS/2 — снова нажатие: Key_Event это знает (консоль) */
	key (k, true);
}

/* Каждый кадр (Sys_SendKeyEvents): клавиши, кнопки мыши, колесо, джойстик — в Key_Event. */
void IN_EvoKeys (void)
{
	uint8_t  bytes[64];
	unsigned n, i;
	int      stale, lost, wheel;
	uint8_t  joy, btn;

	if (!in_lock || !in_mouse)     /* до IN_Init (загрузка в Qcommon_Init) — копить */
		return;
	do
	{
		q2_core->mutex_lock (in_lock);
		stale = q2_core->millis () - keys_time > IN_STALE_MS;
		lost = ps2_lost;
		ps2_lost = 0;
		for (n = 0; n < sizeof(bytes) && ps2_tail != ps2_head; n++)
			bytes[n] = ps2_ring[ps2_tail++];
		joy = stale ? 0 : joy_state;
		btn = (stale || !in_mouse->value) ? 0 : m_buttons;
		wheel = m_dwheel;
		m_dwheel = 0;
		q2_core->mutex_unlock (in_lock);
		if (lost)
			release_all ();
		log_bytes += n;
		for (i = 0; i < n; i++)
			ps2_byte (bytes[i]);
	} while (n == sizeof(bytes));
	/* меню закрылось — настройки на карту Evo, если поменялись (evo_fs.c; выход у Evo — сброс, без «Quit») */
	{
		static int was_menu;

		if (was_menu && cls.key_dest != key_menu)
			q2_evo_store_config ();
		was_menu = cls.key_dest == key_menu;
	}
	if (stale)
	{
		release_all ();
		return;
	}
	for (i = 0; i < 3; i++)
		if ((btn ^ mbtn_old) & (1u << i))
			key (K_MOUSE1 + (int)i, (btn >> i) & 1);
	mbtn_old = btn;
	if (in_mouse->value)
	{
		/* колесо: AVR прибавляет к счётчику 4-й байт пакета IntelliMouse (pentevo_avr_ps2.c), а он больше нуля,
		 * когда колесо крутят к себе (Linux psmouse: REL_WHEEL = −байт) — счётчик растёт, значит, вниз */
		for (; wheel > 0; wheel--)
		{
			key (K_MWHEELDOWN, true);
			key (K_MWHEELDOWN, false);
		}
		for (; wheel < 0; wheel++)
		{
			key (K_MWHEELUP, true);
			key (K_MWHEELUP, false);
		}
	}
	/* джойстик: направления — K_AUX1…4 (вправо, влево, вниз, вверх), огонь — K_JOY1 */
	for (i = 0; i < 5; i++)
		if ((joy ^ joy_old) & (1u << i))
			key (i < 4 ? K_AUX1 + (int)i : K_JOY1, (joy >> i) & 1);
	joy_old = joy;
}

/* Для журнала (q2_app.c, раз в 5 с): пакеты ввода и состояние игры, по которому видно, кто остановил
 * кадр — меню, консоль, пауза, или сервер перестал слать кадры (номер кадра сервера не растёт). */
void IN_EvoLog (int ms)
{
	unsigned n = 0;
	uint8_t  raw[4] = { 0 };

	if (in_lock)
	{
		q2_core->mutex_lock (in_lock);
		n = in_packets;
		in_packets = 0;
		memcpy (raw, log_raw, 4);
		q2_core->mutex_unlock (in_lock);
	}
	q2_core->log ("q2: input %u packets in %d ms; ps2 %u B, downs %u (last %d %d %d %d %d %d), "
		"raw %02X %02X %02X %02X", n, ms, log_bytes, log_downs, log_last[0], log_last[1], log_last[2],
		log_last[3], log_last[4], log_last[5], raw[0], raw[1], raw[2], raw[3]);
	q2_core->log ("q2: state: cls %d dest %d paused %d attract %d server %d; frame %d valid %d, "
		"cl.time %d", (int)cls.state, (int)cls.key_dest, cl_paused ? (int)cl_paused->value : -1,
		(int)cl.attractloop, Com_ServerState (), cl.frame.serverframe, (int)cl.frame.valid, cl.time);
	log_bytes = log_downs = 0;
}

/*
 * Раскладка Evo поверх default.cfg id — только без своего config.cfg (Sys_Init зовёт после exec обоих):
 * W/S — вперёд/назад, A/D — шаг вбок (у id на A — взгляд вверх, на S — глушитель), обзор мышью (freelook),
 * колесо — оружие, джойстик Kempston — как стрелки и Ctrl. Остальное — как у id: Ctrl/мышь 1 — огонь,
 * пробел — прыжок, C — присесть, Shift — бег, Esc — меню, ` — консоль.
 */
void IN_EvoBinds (void)
{
	static const char *binds[][2] = {
		{ "w", "+forward" }, { "s", "+back" }, { "a", "+moveleft" }, { "d", "+moveright" },
		{ "MWHEELUP", "weapprev" }, { "MWHEELDOWN", "weapnext" },
		{ "AUX4", "+forward" }, { "AUX3", "+back" }, { "AUX2", "+left" }, { "AUX1", "+right" },
		{ "JOY1", "+attack" },
	};
	unsigned i;

	if (FS_LoadFile ("config.cfg", NULL) != -1)
		return;                 /* свои привязки игрока — не трогать */
	for (i = 0; i < sizeof(binds) / sizeof(binds[0]); i++)
		Cbuf_AddText (va ("bind %s \"%s\"\n", binds[i][0], binds[i][1]));
	Cbuf_AddText ("set freelook 1\n");
}

/* ------------------------------------------------------------------------- как in_win.c у id */

static void IN_MLookDown (void)
{
	mlooking = true;
}

static void IN_MLookUp (void)
{
	mlooking = false;
	if (!freelook->value && lookspring->value)
		IN_CenterView ();
}

void IN_Init (void)
{
	in_joystick   = Cvar_Get ("in_joystick", "0", CVAR_ARCHIVE);   /* меню «Options» читает его */
	in_mouse      = Cvar_Get ("in_mouse", "1", CVAR_ARCHIVE);
	m_filter      = Cvar_Get ("m_filter", "0", 0);
	in_evo_mscale = Cvar_Get ("in_evo_mscale", "4", CVAR_ARCHIVE);
	Cmd_AddCommand ("+mlook", IN_MLookDown);
	Cmd_AddCommand ("-mlook", IN_MLookUp);
}

void IN_Shutdown (void)
{
}

void IN_Commands (void)
{
}

void IN_Frame (void)
{
}

void IN_Move (usercmd_t *cmd)
{
	static float old_x, old_y;
	float  mx, my, mouse_x, mouse_y;
	int32_t dx, dy;

	if (!in_lock || !in_mouse)
		return;
	q2_core->mutex_lock (in_lock);
	dx = m_dx;
	dy = m_dy;
	m_dx = m_dy = 0;
	q2_core->mutex_unlock (in_lock);
	/* в меню и консоли мышь не крутит взгляд; накопленное — выбросить */
	if (!in_mouse->value || cls.key_dest != key_game)
		return;
	mx = (float)dx * in_evo_mscale->value;
	my = -(float)dy * in_evo_mscale->value;      /* Y Kempston растёт вверх, у id — вниз */
	if (m_filter->value)
	{
		mouse_x = (mx + old_x) * 0.5f;
		mouse_y = (my + old_y) * 0.5f;
	}
	else
	{
		mouse_x = mx;
		mouse_y = my;
	}
	old_x = mx;
	old_y = my;
	mouse_x *= sensitivity->value;
	mouse_y *= sensitivity->value;
	if ((in_strafe.state & 1) || (lookstrafe->value && mlooking))
		cmd->sidemove += m_side->value * mouse_x;
	else
		cl.viewangles[YAW] -= m_yaw->value * mouse_x;
	if ((mlooking || freelook->value) && !(in_strafe.state & 1))
		cl.viewangles[PITCH] += m_pitch->value * mouse_y;
	else
		cmd->forwardmove -= m_forward->value * mouse_y;
}

void IN_Activate (qboolean active)
{
	(void)active;
}

void IN_ActivateMouse (void)
{
}

void IN_DeactivateMouse (void)
{
}
