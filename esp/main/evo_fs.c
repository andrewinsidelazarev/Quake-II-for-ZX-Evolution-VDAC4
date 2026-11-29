/*
 * =====================================================================================================
 * evo_fs.c — файлы игры на карте Evo: сохранения и config.cfg (28.11.2026).
 * =====================================================================================================
 *
 * ЗАЧЕМ (пользователь: «все атрибуты полноценной игры»; «Я на удаленке. Доделывай»)
 *   Файлы, которые пишет Quake 2, живут в памяти ESP (compat.c) — до сброса Evo. Своей карты у ESP нет: файлы
 *   приложений — только через программу Z80 с карты Evo (правило пользователя). Свой запускатель Q2
 *   (launcher/esp_app.asm, ServeFile) делает это так же, как у DOOM VDAC4: ESP шлёт событие E5
 *   [seq16, операция, имя13, второе имя13, смещение32, число16], Z80 делает операцию драйвером FAT32 в папке игры
 *   и отвечает командой 74 [seq16, итог, число16, размер32, данные]; данные записи Z80 забирает сам командами 76
 *   (ответ F6 — порция до 248 байт: кадр к Z80 — не больше 256 байт). Операции: 0 — размер, 1 — чтение до 960
 *   байт, 2 — создать или обнулить, 3 — запись до 960 байт по смещению, 4 — переименовать с заменой, 5 — удалить,
 *   6 — сбросить FAT на карту.
 *
 * ЧТО ЛЕЖИТ НА КАРТЕ (в папке игры, рядом с Q2.ELF и pak; имена 8.3)
 *   CONFIG.CFG — настройки (как config.cfg у id): читается при запуске, пишется, когда закрылось меню (если
 *   поменялся) и при выходе из игры («Quit»).
 *   <ЯЧЕЙКА>.Q2S — сохранение (save/save0…save15, quick): один файл на ячейку — архив файлов save/current
 *   (server.ssv, game.ssv, <уровень>.sav и .sv2) со сжатием PackBits (у .sv2 почти всё — нули, у .sav много).
 *   Пишется во временный Q2SAVE.TMP и переименовывается: оборванная запись не портит прежнее сохранение.
 *
 * ПАМЯТЬ
 *   Сохранение у id — копия всех файлов save/current в save/<ячейка> (SV_CopySaveGame): сотни КБ, которых на ESP
 *   нет. Здесь (крючок SV_CopySaveGameHook) архив пишется на карту прямо из save/current, а в памяти от ячейки
 *   остаётся только начало server.ssv — 32 байта подписи для меню. Загрузка — наоборот: архив с карты прямо в
 *   save/current. Подписи ячеек меню читает лениво (q2_evo_fetch из q2_fopen, compat.c): один раз за запуск.
 */
#include "q2esp.h"
#include "compat.h"
#include "../../port/qcommon/qcommon.h"

#include <string.h>

/* сравнить без учёта регистра (латиница): 0 — равны (Q_stricmp id берёт char *) */
static int icmp (const char *a, const char *b)
{
	for (;; a++, b++)
	{
		int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;

		if (x != y)
			return x - y;
		if (!x)
			return 0;
	}
}

/* строка в буфер size байт, всегда с нулём */
static void copyz (char *dst, const char *src, size_t size)
{
	strncpy (dst, src, size - 1);
	dst[size - 1] = 0;
}

/* ------------------------------------------------------------------------- протокол с Z80 (как у DOOM) */

#define FS_DATA   960u            /* данных в одной операции (кадр Z80 → ESP ~1 КБ) */
/* порция записи в ответе F6. 29.11.2026: 248 → 56 — кадр 63 байта. Общий драйвер Z80 (shared/z80/proto.asm,
 * ZIFI_SPI_DMA) кадр от 64 байт переносит DMA «ОЗУ → ОЗУ»; на плате на первом же F6 в 255 байт (запись config.cfg)
 * запускатель встал — ввод в игре пропал, файл на карте остался пустым («no answer from Z80 (op 3)»).
 * Тот же предел — PIECE в launcher/esp_app.asm. */
#define FS_PIECE  56u
#define FS_WAIT_MS 10000u

static void     *fs_mutex, *fs_signal;
static uint16_t  fs_seq, fs_wanted, fs_received, fs_write_sent;
static int       fs_awaiting, fs_status, fs_op;
static uint32_t  fs_size;
static uint8_t   fs_response[FS_DATA], fs_write[FS_DATA], fs_piece[7 + FS_PIECE];
static int       fs_ready;        /* 0 — замка нет или Z80 однажды не ответил: дальше не спрашивать */

static uint16_t rd16 (const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32 (const uint8_t *p) { return rd16 (p) | ((uint32_t)rd16 (p + 2) << 16); }
static void wr16 (uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32 (uint8_t *p, uint32_t v) { wr16 (p, v); wr16 (p + 2, v >> 16); }

/* q2_app.c, start: замок и сигнал — до первой операции */
void q2_evo_open (void)
{
	if (!fs_mutex)
		fs_mutex = q2_core->mutex_create ();
	if (!fs_signal)
		fs_signal = q2_core->signal_create ();
	fs_ready = fs_mutex && fs_signal;
}

/* Команды Z80 0x74 (итог операции) и 0x76 (порция данных записи). q2_app.c, command. 1 — команда наша. */
int q2_evo_command (uint8_t cmd, const uint8_t *p, unsigned n)
{
	uint8_t ok = 0;

	if (!fs_mutex)
		return 0;
	if (cmd == 0x74)
	{
		q2_core->mutex_lock (fs_mutex);
		if (n >= 9 && n <= 9 + FS_DATA && fs_awaiting && rd16 (p) == fs_seq && rd16 (p + 3) == n - 9 &&
		    n - 9 <= fs_wanted && (fs_op == 1 || n == 9))
		{
			fs_status = p[2];
			fs_size = rd32 (p + 5);
			fs_received = (uint16_t)(n - 9);
			memcpy (fs_response, p + 9, fs_received);
			ok = 1;
		}
		if (q2_core->reply (0xF4, &ok, 1) != ZM_OK)
			ok = 0;
		if (ok)
			fs_awaiting = 0;
		q2_core->mutex_unlock (fs_mutex);
		if (ok)
			q2_core->signal_give (fs_signal);
		return 1;
	}
	if (cmd == 0x76)
	{
		/* 76 [seq, смещение] → F6 [seq, 1, смещение, число, данные]; чужое — F6 [seq, 0, 0, 0] */
		uint8_t  rejected[7] = { 0 };
		unsigned at;

		if (n >= 2)
			memcpy (rejected, p, 2);
		q2_core->mutex_lock (fs_mutex);
		at = n == 4 ? rd16 (p + 2) : 0;
		if (n == 4 && fs_awaiting && fs_op == 3 && rd16 (p) == fs_seq && at < fs_wanted && at <= fs_write_sent)
		{
			unsigned count = fs_wanted - at;

			if (count > FS_PIECE)
				count = FS_PIECE;
			memcpy (fs_piece, p, 2);
			fs_piece[2] = 1;
			wr16 (fs_piece + 3, at);
			wr16 (fs_piece + 5, count);
			memcpy (fs_piece + 7, fs_write + at, count);
			if (q2_core->reply (0xF6, fs_piece, (uint16_t)(7 + count)) == ZM_OK && at + count > fs_write_sent)
				fs_write_sent = (uint16_t)(at + count);
		}
		else
			q2_core->reply (0xF6, rejected, sizeof(rejected));
		q2_core->mutex_unlock (fs_mutex);
		return 1;
	}
	return 0;
}

/* Одна операция. 0 — сделано; иначе код ошибки драйвера (или −1 — Z80 не ответил). */
static int fs_call (unsigned op, const char *name, const char *other, uint32_t offset, void *data, unsigned length,
                    uint32_t *size)
{
	uint8_t  req[35] = { 0 };
	uint32_t t0;

	if (!fs_ready || length > FS_DATA || strlen (name) > 12 || (other && strlen (other) > 12))
		return -1;
	q2_core->mutex_lock (fs_mutex);
	fs_seq++;
	fs_awaiting = 1;
	fs_received = 0;
	fs_wanted = (uint16_t)length;
	fs_op = (int)op;
	fs_write_sent = 0;
	wr16 (req, fs_seq);
	req[2] = (uint8_t)op;
	strcpy ((char *)req + 3, name);
	if (other)
		strcpy ((char *)req + 16, other);
	wr32 (req + 29, offset);
	wr16 (req + 33, length);
	if (op == 3 && length)
		memcpy (fs_write, data, length);
	q2_core->mutex_unlock (fs_mutex);
	if (q2_core->event (0xE5, req, sizeof(req), 1000) != ZM_OK)
	{
		q2_core->log ("q2: evo file: event queue full (op %u %s)", op, name);
		return -1;
	}
	t0 = q2_core->millis ();
	for (;;)
	{
		int done, r;

		q2_core->signal_wait (fs_signal, 20);
		q2_core->mutex_lock (fs_mutex);
		done = !fs_awaiting;
		r = fs_status;
		if (done)
		{
			if (size)
				*size = fs_size;
			if (op == 1 && !r)
			{
				if (fs_received != length)
					r = -1;
				else
					memcpy (data, fs_response, length);
			}
		}
		else if (q2_core->millis () - t0 > FS_WAIT_MS)
			fs_awaiting = 0;
		q2_core->mutex_unlock (fs_mutex);
		if (done)
		{
			/* 29.11.2026: на плате после первой записи config.cfg (меню закрылось) ввод в игре пропал — каждая
			 * операция, кроме кусков чтения и записи, и любая медленная или с ошибкой — в журнал */
			uint32_t ms = q2_core->millis () - t0;

			if ((op != 1 && op != 3) || r || ms > 1000u)
				q2_core->log ("q2: evo file: op %u %s%s%s -> %d in %u ms", op, name, other ? " " : "",
				              other ? other : "", r, (unsigned)ms);
			return r;
		}
		if (q2_core->millis () - t0 > FS_WAIT_MS)
		{
			/* запускатель Z80 без файлов (старый пакет) — больше не спрашивать */
			q2_core->log ("q2: evo file: no answer from Z80 (op %u %s) — files stay in memory", op, name);
			fs_ready = 0;
			return -1;
		}
	}
}

/* Прочитать len байт с offset (кусками по FS_DATA). 0 — прочитано. */
static int evo_read (const char *name, uint32_t offset, void *data, uint32_t len)
{
	uint8_t *p = data;

	while (len)
	{
		unsigned n = len > FS_DATA ? FS_DATA : (unsigned)len;

		if (fs_call (1, name, NULL, offset, p, n, NULL))
			return -1;
		p += n;
		offset += n;
		len -= n;
	}
	return 0;
}

/* Последовательная запись файла через буфер FS_DATA. */
typedef struct
{
	const char *name;
	uint32_t    off;           /* смещение начала буфера в файле */
	unsigned    n;             /* байт в буфере */
	uint8_t     buf[FS_DATA];
	int         err;
} evo_writer_t;

static void ew_flush (evo_writer_t *w)
{
	if (w->n && !w->err && fs_call (3, w->name, NULL, w->off, w->buf, w->n, NULL))
		w->err = 1;
	w->off += w->n;
	w->n = 0;
}

static void ew_put (evo_writer_t *w, const void *data, uint32_t len)
{
	const uint8_t *p = data;

	while (len && !w->err)
	{
		unsigned k = FS_DATA - w->n;

		if (k > len)
			k = (unsigned)len;
		memcpy (w->buf + w->n, p, k);
		w->n += k;
		p += k;
		len -= k;
		if (w->n == FS_DATA)
			ew_flush (w);
	}
}

static uint32_t ew_tell (const evo_writer_t *w)
{
	return w->off + w->n;
}

/* Последовательное чтение файла через буфер FS_DATA. */
typedef struct
{
	const char *name;
	uint32_t    size, off;     /* размер файла; смещение начала буфера */
	unsigned    n, pos;        /* байт в буфере; позиция в нём */
	uint8_t     buf[FS_DATA];
	int         err;
} evo_reader_t;

static int er_byte (evo_reader_t *r)
{
	if (r->pos == r->n)
	{
		uint32_t left;

		r->off += r->n;
		r->pos = r->n = 0;
		left = r->off < r->size ? r->size - r->off : 0;
		if (!left || r->err)
		{
			r->err = 1;
			return -1;
		}
		r->n = left > FS_DATA ? FS_DATA : (unsigned)left;
		if (evo_read (r->name, r->off, r->buf, r->n))
		{
			r->err = 1;
			r->n = 0;
			return -1;
		}
	}
	return r->buf[r->pos++];
}

static int er_get (evo_reader_t *r, void *data, uint32_t len)
{
	uint8_t *p = data;

	while (len--)
	{
		int c = er_byte (r);

		if (c < 0)
			return -1;
		*p++ = (uint8_t)c;
	}
	return 0;
}

/* ------------------------------------------------------------------------- сжатие PackBits */

/* Упаковать данные файла в писателя: управляющий байт c < 128 — дальше c+1 байт как есть; c ≥ 128 — повтор
 * следующего байта c−125 раз (3…130). Возвращает число упакованных байт. */
static uint32_t pack_put (evo_writer_t *w, const uint8_t *s, uint32_t len)
{
	uint32_t i = 0, start = ew_tell (w);

	while (i < len)
	{
		uint32_t run = 1, lit;

		while (i + run < len && run < 130 && s[i + run] == s[i])
			run++;
		if (run >= 3)
		{
			uint8_t hdr[2] = { (uint8_t)(run + 125), s[i] };

			ew_put (w, hdr, 2);
			i += run;
			continue;
		}
		/* литералы — до следующего повтора из трёх или 128 байт */
		lit = 0;
		while (i + lit < len && lit < 128)
		{
			if (i + lit + 2 < len && s[i + lit] == s[i + lit + 1] && s[i + lit] == s[i + lit + 2])
				break;
			lit++;
		}
		{
			uint8_t c = (uint8_t)(lit - 1);

			ew_put (w, &c, 1);
			ew_put (w, s + i, lit);
		}
		i += lit;
	}
	return ew_tell (w) - start;
}

/* Распаковать packed байт из читателя в файл f (raw байт; limit — записать только первые limit байт, 0 — все;
 * файлы save/ в памяти сжаты блоками сами — compat.c, поэтому пишем подряд через q2_fwrite). 0 — сошлось. */
static int unpack_to (evo_reader_t *r, uint32_t packed, uint32_t raw, FILE *f, uint32_t limit)
{
	uint8_t  out[256];
	uint32_t got = 0, used = 0, n = 0;

	if (!limit)
		limit = raw;
	while (used < packed)
	{
		int c = er_byte (r), k, i;

		if (c < 0)
			return -1;
		used++;
		k = c < 128 ? c + 1 : c - 125;
		if (got + (uint32_t)k > raw || (c < 128 && used + (uint32_t)k > packed))
			return -1;
		if (c >= 128)
		{
			int v = er_byte (r);

			if (v < 0)
				return -1;
			used++;
			for (i = 0; i < k; i++)
			{
				if (got + (uint32_t)i < limit)
					out[n++] = (uint8_t)v;
				if (n == sizeof(out))
				{
					q2_fwrite (out, 1, n, f);
					n = 0;
				}
			}
		}
		else
		{
			used += (uint32_t)k;
			for (i = 0; i < k; i++)
			{
				int v = er_byte (r);

				if (v < 0)
					return -1;
				if (got + (uint32_t)i < limit)
					out[n++] = (uint8_t)v;
				if (n == sizeof(out))
				{
					q2_fwrite (out, 1, n, f);
					n = 0;
				}
			}
		}
		got += (uint32_t)k;
		if (got >= limit && limit < raw)
			break;                          /* нужна только подпись — дальше не читать */
	}
	if (n)
		q2_fwrite (out, 1, n, f);
	return got == raw || (limit < raw && got >= limit) ? 0 : -1;
}

/* ------------------------------------------------------------------------- архив ячейки сохранения */

#define ARC_MAGIC "Q2S1"
#define ARC_NAME  24              /* имя файла в архиве (без папки), с нулём */

/* Имя ячейки → 8.3 на карте: save3 → SAVE3.Q2S. Не годится (длиннее 8, не буквы-цифры) — 0. */
static int slot_file (const char *dir, char out[13])
{
	int i;

	for (i = 0; dir[i]; i++)
	{
		char c = dir[i];

		if (i >= 8 || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
			return 0;
		out[i] = (char)(c >= 'a' && c <= 'z' ? c - 32 : c);
	}
	if (!i)
		return 0;
	strcpy (out + i, ".Q2S");
	return 1;
}

/* Убрать из памяти все файлы папки save/<dir>. */
static void wipe_dir (const char *dir)
{
	char        pat[MAX_OSPATH];
	const char *f;
	int         it = 0;

	Com_sprintf (pat, sizeof(pat), "%s/save/%s/*", FS_Gamedir (), dir);
	while ((f = q2_mem_find (pat, &it)) != NULL)
	{
		char name[MAX_OSPATH];

		copyz (name, f, sizeof(name));
		q2_remove (name);
	}
}

/* Один файл save/current/<short> — в архив. 0 — файла нет или записан. */
static int arc_add (evo_writer_t *w, const char *shortname)
{
	static uint8_t chunk[2048];
	char     path[MAX_OSPATH], ent[ARC_NAME + 8];
	FILE    *f;
	long     len;
	size_t   got;
	uint32_t at, packed = 0;

	Com_sprintf (path, sizeof(path), "%s/save/current/%s", FS_Gamedir (), shortname);
	f = q2_fopen (path, "rb");
	if (!f)
		return 0;
	q2_fseek (f, 0, SEEK_END);
	len = q2_ftell (f);
	q2_fseek (f, 0, SEEK_SET);
	if (len < 0)
	{
		q2_fclose (f);
		return -1;
	}
	memset (ent, 0, sizeof(ent));
	copyz (ent, shortname, ARC_NAME);
	wr32 ((uint8_t *)ent + ARC_NAME, (uint32_t)len);
	at = ew_tell (w);
	ew_put (w, ent, sizeof(ent));                   /* упакованная длина — после данных, на её место */
	/* файл в памяти сжат блоками (compat.c) — читать подряд кусками и упаковывать для карты */
	while ((got = q2_fread (chunk, 1, sizeof(chunk), f)) > 0 && !w->err)
		packed += pack_put (w, chunk, (uint32_t)got);
	q2_fclose (f);
	ew_flush (w);
	wr32 ((uint8_t *)ent + ARC_NAME + 4, packed);
	if (!w->err && fs_call (3, w->name, NULL, at + ARC_NAME + 4, ent + ARC_NAME + 4, 4, NULL))
		w->err = 1;
	return w->err ? -1 : 0;
}

/* save/current → карта (ячейка dst). 1 — записано. */
static int store_slot (const char *dst)
{
	static evo_writer_t w;
	char        card[13], pat[MAX_OSPATH], first[32];
	const char *f;
	int         it = 0, nfiles = 0, plen;
	uint32_t    t0 = q2_core->millis ();
	FILE       *s;

	if (!slot_file (dst, card) || fs_call (2, "Q2SAVE.TMP", NULL, 0, NULL, 0, NULL))
		return 0;
	memset (&w, 0, sizeof(w));
	w.name = "Q2SAVE.TMP";
	ew_put (&w, ARC_MAGIC, 4);
	if (arc_add (&w, "server.ssv") || arc_add (&w, "game.ssv"))
		w.err = 1;
	nfiles = 2;
	Com_sprintf (pat, sizeof(pat), "%s/save/current/*", FS_Gamedir ());
	plen = (int)strlen (pat) - 1;
	while (!w.err && (f = q2_mem_find (pat, &it)) != NULL)
	{
		const char *sn = f + plen;

		if (!icmp (sn, "server.ssv") || !icmp (sn, "game.ssv"))
			continue;
		if (arc_add (&w, sn))
			w.err = 1;
		nfiles++;
	}
	{
		uint8_t end[ARC_NAME + 8] = { 0 };          /* конец архива — пустое имя */

		ew_put (&w, end, sizeof(end));
		ew_flush (&w);
	}
	if (w.err || fs_call (6, "Q2SAVE.TMP", NULL, 0, NULL, 0, NULL) ||
	    fs_call (4, "Q2SAVE.TMP", card, 0, NULL, 0, NULL) || fs_call (6, card, NULL, 0, NULL, 0, NULL))
	{
		q2_core->log ("q2: save %s: card write failed — kept in memory only", dst);
		return 0;
	}
	q2_core->log ("q2: save %s → %s: %u files, %u bytes in %u ms", dst, card, (unsigned)nfiles,
	              (unsigned)w.off, (unsigned)(q2_core->millis () - t0));
	/* в памяти от ячейки — только подпись server.ssv (32 байта) для меню «Load game» */
	wipe_dir (dst);
	Com_sprintf (pat, sizeof(pat), "%s/save/current/server.ssv", FS_Gamedir ());
	memset (first, 0, sizeof(first));
	s = q2_fopen (pat, "rb");
	if (s)
	{
		q2_fread (first, 1, sizeof(first), s);
		q2_fclose (s);
	}
	Com_sprintf (pat, sizeof(pat), "%s/save/%s/server.ssv", FS_Gamedir (), dst);
	s = q2_fopen (pat, "wb");
	if (s)
	{
		q2_fwrite (first, 1, sizeof(first), s);
		q2_fclose (s);
	}
	return 1;
}

/* Архив ячейки с карты → save/<into> (только первый файл и первые limit байт, если limit; иначе все). */
static int fetch_slot (const char *slot, const char *into, uint32_t limit)
{
	static evo_reader_t r;
	char     card[13], magic[4];
	uint32_t size, t0 = q2_core->millis ();
	unsigned nfiles = 0;

	if (!slot_file (slot, card) || fs_call (0, card, NULL, 0, NULL, 0, &size) || size < 4)
		return 0;
	memset (&r, 0, sizeof(r));
	r.name = card;
	r.size = size;
	if (er_get (&r, magic, 4) || memcmp (magic, ARC_MAGIC, 4))
	{
		q2_core->log ("q2: load %s: %s is not a save archive", slot, card);
		return 0;
	}
	if (!limit)
		wipe_dir (into);
	for (;;)
	{
		uint8_t  ent[ARC_NAME + 8];
		uint32_t raw, packed;
		char     path[MAX_OSPATH];
		FILE    *f;
		int      bad;

		if (er_get (&r, ent, sizeof(ent)))
			break;
		if (!ent[0])
			break;                                  /* конец архива */
		ent[ARC_NAME - 1] = 0;
		raw = rd32 (ent + ARC_NAME);
		packed = rd32 (ent + ARC_NAME + 4);
		Com_sprintf (path, sizeof(path), "%s/save/%s/%s", FS_Gamedir (), into, (char *)ent);
		f = q2_fopen (path, "wb");
		if (!f)
			break;
		bad = unpack_to (&r, packed, raw, f, limit);
		q2_fclose (f);
		if (bad)
		{
			q2_remove (path);
			break;
		}
		nfiles++;
		if (limit)
			return 1;
	}
	if (r.err && !nfiles)
		return 0;
	q2_core->log ("q2: load %s ← %s: %u files in %u ms", slot, card, nfiles, (unsigned)(q2_core->millis () - t0));
	return nfiles > 0;
}

/* SV_CopySaveGameHook (sv_ccmds.c): сохранение и загрузка — через карту. 1 — сделано здесь. */
static int copy_savegame (char *src, char *dst)
{
	if (!fs_ready)
		return 0;
	if (!icmp (src, "current") && icmp (dst, "current"))
		return store_slot (dst);
	if (icmp (src, "current") && !icmp (dst, "current"))
		return fetch_slot (src, "current", 0);
	return 0;
}

/* ------------------------------------------------------------------------- ленивое чтение для q2_fopen */

static char tried[24][MAX_QPATH];
static int  ntried;

static int tried_once (const char *key)
{
	int i;

	for (i = 0; i < ntried; i++)
		if (!icmp (tried[i], key))
			return 1;
	if (ntried < (int)(sizeof(tried) / sizeof(tried[0])))
		copyz (tried[ntried++], key, MAX_QPATH);
	return 0;
}

/* compat.c q2_fopen: файла нет в памяти — может, он на карте. config.cfg — весь; подпись ячейки
 * (save/<ячейка>/server.ssv) — 32 байта. Каждый — один раз за запуск. */
void q2_evo_fetch (const char *path)
{
	const char *s, *sv;
	char        dir[16];
	size_t      n;

	if (!fs_ready)
		return;
	n = strlen (path);
	if (n >= 10 && !icmp (path + n - 10, "config.cfg") && (n == 10 || path[n - 11] == '/'))
	{
		uint32_t size;
		uint8_t *data;
		FILE    *f;

		if (tried_once ("config.cfg") || fs_call (0, "CONFIG.CFG", NULL, 0, NULL, 0, &size) || !size ||
		    size > 64u * 1024u)
			return;
		f = q2_fopen (path, "wb");
		if (!f)
			return;
		{
			uint8_t z = 0;

			q2_fseek (f, (long)size - 1, SEEK_SET);
			q2_fwrite (&z, 1, 1, f);
		}
		q2_fclose (f);
		data = q2_mem_data (path);
		if (!data || evo_read ("CONFIG.CFG", 0, data, size))
			q2_remove (path);
		else
			q2_core->log ("q2: config.cfg from the Evo card, %u bytes", (unsigned)size);
		return;
	}
	s = strstr (path, "/save/");
	sv = s ? strchr (s + 6, '/') : NULL;
	if (!sv || icmp (sv + 1, "server.ssv") || (size_t)(sv - (s + 6)) >= sizeof(dir))
		return;
	memcpy (dir, s + 6, (size_t)(sv - (s + 6)));
	dir[sv - (s + 6)] = 0;
	if (!icmp (dir, "current") || tried_once (dir))
		return;
	fetch_slot (dir, dir, 32);
}

/* ------------------------------------------------------------------------- config.cfg на карту */

static uint32_t cfg_sum;          /* сумма записанного на карту (не писать то же самое) */

static uint32_t sum32 (const uint8_t *p, uint32_t n)
{
	uint32_t h = 2166136261u;

	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}

/* Записать config.cfg (CL_WriteConfiguration) и, если он другой, — на карту. */
void q2_evo_store_config (void)
{
	void     CL_WriteConfiguration (void);
	char     path[MAX_OSPATH];
	uint8_t *data;
	FILE    *f;
	long     len;
	uint32_t h;
	evo_writer_t *w;

	if (!fs_ready)
		return;
	CL_WriteConfiguration ();
	Com_sprintf (path, sizeof(path), "%s/config.cfg", FS_Gamedir ());
	f = q2_fopen (path, "rb");
	if (!f)
		return;
	q2_fseek (f, 0, SEEK_END);
	len = q2_ftell (f);
	q2_fclose (f);
	data = len > 0 ? q2_mem_data (path) : NULL;
	if (!data)
		return;
	h = sum32 (data, (uint32_t)len);
	if (h == cfg_sum)
		return;
	w = q2_malloc (sizeof(*w));
	memset (w, 0, sizeof(*w));
	w->name = "CONFIG.CFG";
	if (fs_call (2, "CONFIG.CFG", NULL, 0, NULL, 0, NULL))
		w->err = 1;
	ew_put (w, data, (uint32_t)len);
	ew_flush (w);
	if (!w->err && !fs_call (6, "CONFIG.CFG", NULL, 0, NULL, 0, NULL))
	{
		cfg_sum = h;
		q2_core->log ("q2: config.cfg → Evo card, %u bytes", (unsigned)len);
	}
	q2_free (w);
}

/* Крючок сохранений — в sv_ccmds.c (Sys_Init зовёт до первой игры). */
void q2_evo_hooks (void)
{
	extern int (*SV_CopySaveGameHook) (char *src, char *dst);

	SV_CopySaveGameHook = copy_savegame;
}
