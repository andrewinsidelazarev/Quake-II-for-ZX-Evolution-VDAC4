#!/usr/bin/env python3
"""Пакет Quake 2 для карты Evo: Q2.SPG (запускатель ESP App SPG), Q2.ELF, Q2.BIN — в dist/Q2.

    python tools/package.py [--core путь/к/bz_top.bin] [--paks PAK0.PAK,PAK1.PAK,PAK2.PAK]

ЧТО В ПАКЕТЕ И ЗАЧЕМ
  Q2.SPG — общий запускатель приложений ESP (VDAC4 «Network/ESP App SPG», build.bat ИМЯ.ELF ЯДРО.BIN
  ДАННЫЕ…). Внутри — сам Q2.ELF и ядро ПЛИС Q2.BIN («бомж-3D», gpu/rtl). Запускатель:
    1. находит на карте Evo папку, где лежат копия Q2.ELF и PAK0.PAK (папку помнит ESP — path.cfg);
    2. шлёт в ESP ядро (флаг 2: Evo → ESP32 → LINK → BL616 → ПЛИС, мимо microSD Tang — правило
       пользователя 23.11), потом ELF;
    3. pak-файлы ставит на учёт (прошивка 0.1.167+ на флешку их не копирует) и, пока игра идёт, отдаёт ESP
       их куски по запросу; с прошивкой 0.1.175+ pak, который пользователь сам положил на флешку USB в любую
       папку внутри /SYSTEM/CACHE, читается оттуда (все pak — из одной папки);
    4. APP_START — Q2.ELF грузит ядро и начинает игру; дальше запускатель шлёт в ESP клавиатуру PS/2, мышь
       и джойстик Kempston (команда 0x75). Запускатель — свой (launcher/esp_app.asm, 28.11.2026): общий
       esp_app.asm плюс ввод; выход из игры — сбросом Evo (F12).
  Q2.ELF и Q2.BIN рядом с SPG — копии: по Q2.ELF запускатель узнаёт папку, Q2.BIN — для справки.
  pak-файлы в пакет не входят: это файлы id Software, их кладёт сам владелец игры (полная версия —
  PAK0.PAK, PAK1.PAK, PAK2.PAK из baseq2; демо — только PAK0.PAK, тогда --paks PAK0.PAK).

КАК СОБИРАЕТСЯ (как build.bat запускателя, но во временной папке: сборки в репозитории VDAC4 не
трогаются)
  - образ ядра проверяется теми же правилами, что у прошивки ESP и BL616 (core_cache_client.cpp):
    синхрослово A5C3 и IDCODE GW2AR-18, адрес перехода multiboot 0, метка VDAC4 в UserCode;
  - prep.py --out (куски ELF и ядра по 16 КБ, app_cfg.inc, spgbld.ini), sjasmplus над копией
    esp_app.asm, spgbld (из ZiFi SPG/_spg, текущая папка — ESP App SPG/_spg: пути блоков в ini — от неё);
  - итог и SHA-256 — в dist/Q2, рядом README.txt: что куда класть на карту.
Временное — в E:/zx/cache/tmp/q2esp/package (диск C: не трогается).
"""
import argparse
import re
import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]                        # E:/zx/Quake2
VDAC4_NET = Path(r'E:\zx\Tang Nano 20k VDAC\VDAC4\ESP32 S3 Zero N8R8\Network')
SPG_SRC = VDAC4_NET / 'ESP App SPG'
LAUNCHER = ROOT / 'launcher' / 'esp_app.asm'   # свой запускатель Q2: ввод Evo (28.11.2026)
# драйвер FAT32 — своя копия (01.12.2026, третьи стороны — third_party/fat32/README.md): коммит 068eea7 исходного
# репозитория FAT32-Driver-ZX-Evolution; копия в VDAC4 (shared/fat32) старше — e728390
FAT32 = ROOT / 'third_party' / 'fat32'
SPGBLD_DIR = VDAC4_NET / 'ZiFi SPG' / '_spg'
SJASM = Path(os.environ.get('SJASMPLUS', r'E:\zx\z80\zuma\sjasmplus.exe'))
STAGE = Path(r'E:\zx\cache\tmp\q2esp\package')
# Ядро 0.02 (24.11.2026, SPEC 0.4: кадры md2 — в SDRAM ядра, чтение по LINK) — выпуск с README и отчётами
# Gowin в gpu/rtl/release (раньше — сборка d прямо из стадии в кэше, ядро 0.01)
# Ядро 0.03 (24.11.2026): FIFO_FREE в коде Грея (LINK 0x1C), запись цвета в F без adv — тайминг
# Ядро 0.04 (27.11.2026): ножницы растеризатора со знаком (вершины левее окна), ступень H кэша текстур — тайминг
# Ядро 0.05 (02.12.2026): вывод — строка 0 в гашении, строка источника один раз и заранее, запрос не рвёт выборку
DEFAULT_CORE = ROOT / 'gpu' / 'rtl' / 'release' / '0.05' / 'Q2.BIN'
DIST = ROOT / 'dist' / 'Q2'
SPG_NAME = '_Q2.SPG'              # имя запускателя на карте Evo (первым в списке Wild Commander)


def check_core(bits: bytes) -> str:
    """Те же проверки, что checkImage прошивки: иначе ESP ответит «не ядро» (3) и ELF не уйдёт."""
    head, tail = bits[:128], bits[-64:]
    i = next((k for k in range(64) if head[k] == 0xA5 and head[k + 1] == 0xC3), None)
    if i is None or head[i + 2:i + 10] != bytes([6, 0, 0, 0, 0, 0, 8, 0x1B]):
        raise SystemExit('ядро: не битстрим GW2AR-18 (нет синхрослова или IDCODE)')
    j, jump = i + 10, None
    while j + 8 <= 128 and head[j] != 0x3B:
        if head[j:j + 4] == bytes([0xD2, 0, 0xFF, 0xFF]):
            jump = head[j + 4:j + 8]
            break
        j += 4
    if jump is None or any(jump):
        raise SystemExit('ядро: адрес перехода multiboot не 0 — не вернулось бы в слот 0')
    for k in range(57):
        if tail[k] == 0x0A and tail[k + 1:k + 4] == b'\0\0\0' and tail[k + 4:k + 7] == b'VD4':
            return 'VD4' + chr(tail[k + 7])
    raise SystemExit('ядро: нет метки VDAC4 в UserCode')


# --- заставка (29.11.2026, пользователь: «до включения ядра и после отличаться не должны») ------------------
# Одна картинка (assets/tittle+.png, 16:9) — дважды, в палитре Quake 2 (pics/colormap.pcx из pak0):
#   - запускатель Z80 до включения ядра: TS-Conf 256 цветов 360×288 — весь кадр Evo 720×576 без бордюра,
#     который Tang растягивает на 1280×720 (ASPECT 16:9) или 960×720 по центру (4:3). Строка — 512 байт,
#     288 строк — 9 страниц с TITLE_PAGE; палитра — в CRAM (title_pal.bin в коде запускателя, канал 0…24);
#   - ESP после включения ядра: ZXTITLE.PCX 424×240 (вывод ядра Q2 ×3 = 1272×720), файл данных рядом с pak:
#     Q2 открывает его как pics/zxtitle.pcx (cl_scrn.c, SCR_DrawTitleBack; при ASPECT 4:3 — 320 точек в середине).
# Индексы картинки — только 0 и 16…239: 1…15 и 240…255 у TS-Conf могут держать цвета ZX (бордюр ошибки, экран
# после выхода), их CRAM запускатель не трогает — кроме 8 и 12 (серые прорези ползунка).
# Полоса — прежний ползунок Q2 (пользователь: «Верни прогресс-бар как был»): ESP рисует его сам, как раньше
# (рельс из знаков conchars 128/129/130, 24 знака под картинкой, прорезь — строки 3–4, цвета 12 и 8); Z80 —
# тот же рельс, пересчитанный в свои точки (те же точки экрана 1280×720), и первую треть прорези.
TITLE_ART = ROOT / 'assets' / 'tittle+.png'      # 29.11.2026: новая картинка («старая не годится по стилю игры»)
TITLE_PCX = 'ZXTITLE.PCX'
TITLE_PAGE = 0x90                  # 9 страниц #90…#98 (выше рабочей #87)
TITLE_ALLOWED = [0] + list(range(16, 240))
# ползунок у ESP (cl_scrn.c, 424×240): рельс 24 знака с x 116, y 212; прорезь — x 122…301, строки 215 (цвет 12)
# и 216 (цвет 8); первую треть прорези (LB_TITLE_Z80) закрашивает Z80
LB_X, LB_Y, LB_CHARS, LB_SLOT_X, LB_SLOT_Y = 116, 212, 24, 6, 3
LB_GRAY = (12, 8)
# доли первой трети по этапам (из 72): папка 3, ядро до 21, ELF до 57, модули 60, файлы данных — вся
TITLE_SHARE = (3, 21, 57, 60, 72)
Q2_PAK0 = ROOT / 'data' / 'baseq2' / 'pak0.pak'


def q2_palette() -> list:
    import struct
    with open(Q2_PAK0, 'rb') as f:
        magic, ofs, length = struct.unpack('<4sii', f.read(12))
        f.seek(ofs)
        raw = f.read(length)
        for i in range(0, length, 64):
            name, pos, size = struct.unpack('<56sii', raw[i:i + 64])
            if name.split(b'\0')[0] == b'pics/colormap.pcx':
                f.seek(pos + size - 768)
                return list(f.read(768))
    raise SystemExit(f'нет pics/colormap.pcx в {Q2_PAK0}')


def pcx8(img) -> bytes:
    """PCX 8 бит с палитрой (как у id: R_LoadPCX ждёт version 5, encoding 1, bpp 8, палитра в конце)."""
    import struct
    w, h = img.size
    px = img.load()
    out = bytearray(struct.pack('<BBBBHHHHHH48sBBHH58s', 10, 5, 1, 8, 0, 0, w - 1, h - 1, 72, 72, bytes(48), 0, 1,
                                w, 1, bytes(58)))
    for y in range(h):
        x = 0
        while x < w:
            c, n = px[x, y], 1
            while x + n < w and n < 63 and px[x + n, y] == c:
                n += 1
            if n > 1 or c >= 0xC0:
                out += bytes((0xC0 | n, c))
            else:
                out.append(c)
            x += n
    return bytes(out) + b'\x0c' + bytes(img.getpalette()[:768])


def make_title(build: Path, dist: Path, core_len: int, elf_len: int):
    from PIL import Image
    pal = q2_palette()
    masked = pal[:]
    for i in range(256):
        if i not in TITLE_ALLOWED:
            masked[i * 3:i * 3 + 3] = [0, 0, 0]
    palimg = Image.new('P', (1, 1))
    palimg.putpalette(masked)
    art = Image.open(TITLE_ART).convert('RGB')

    def screen(w, h):
        q = art.resize((w, h), Image.Resampling.LANCZOS).quantize(palette=palimg, dither=Image.Dither.FLOYDSTEINBERG)
        px = q.load()
        for y in range(h):
            for x in range(w):
                if px[x, y] not in TITLE_ALLOWED:
                    px[x, y] = 0
        q.putpalette(pal)
        return q

    # рельс ползунка у ESP: знаки 128, 129…, 130 из conchars (255 — прозрачно)
    import io
    with open(Q2_PAK0, 'rb') as f:
        import struct
        magic, ofs, length = struct.unpack('<4sii', f.read(12))
        f.seek(ofs)
        raw_dir = f.read(length)
        for i in range(0, length, 64):
            name, pos, size = struct.unpack('<56sii', raw_dir[i:i + 64])
            if name.split(b'\0')[0] == b'pics/conchars.pcx':
                f.seek(pos)
                chars = Image.open(io.BytesIO(f.read(size))).load()
    rail = [[255] * (8 * LB_CHARS) for _ in range(8)]
    for k in range(LB_CHARS):
        c = 128 if k == 0 else 130 if k == LB_CHARS - 1 else 129
        for y in range(8):
            for x in range(8):
                rail[y][8 * k + x] = chars[(c & 15) * 8 + x, (c >> 4) * 8 + y]

    def esp_of_z80(zx, zy):               # точка Z80 360×288 → точка ESP 424×240 через экран 1280×720 (ESP: ×3 с 4-й)
        return int(((zx + 0.5) * 1280 / 360 - 4) // 3), int((zy + 0.5) * 720 / 288 // 3)

    z80 = screen(360, 288)
    zp = z80.load()
    slot = {}                             # строка Z80 → (первая, последняя точка прорези, цвет)
    for zy in range(288):
        for zx in range(360):
            ex, ey = esp_of_z80(zx, zy)
            if LB_X <= ex < LB_X + 8 * LB_CHARS and LB_Y <= ey < LB_Y + 8:
                g = rail[ey - LB_Y][ex - LB_X]
                if g != 255:
                    zp[zx, zy] = g
                if ey - LB_Y in (LB_SLOT_Y, LB_SLOT_Y + 1) and LB_X + LB_SLOT_X <= ex < LB_X + 8 * LB_CHARS - LB_SLOT_X:
                    lo, hi, col = slot.get(zy, (zx, zx, LB_GRAY[ey - LB_Y - LB_SLOT_Y]))
                    slot[zy] = (min(lo, zx), max(hi, zx), col)
    raw = bytearray(288 * 512)
    for y in range(288):
        raw[y * 512:y * 512 + 360] = bytes(zp[x, y] for x in range(360))
    for i in range(9):
        (build / f'title{i}.bin').write_bytes(raw[i * 0x4000:(i + 1) * 0x4000])
    cram = bytearray()
    # CRAM TS-Conf: слово %0RRRRRGG GGGBBBBB, канал 0…24 — Tang (как CPLD VDAC2) даёт из него round(v·255/24);
    # по шкале 0…31 Unreal NG показал экран Z80 на 26 % ярче, чем тот же экран у ESP
    for i in range(240):
        r, g, b = (round(pal[i * 3 + k] * 24 / 255) for k in range(3))
        cram += ((r << 10) | (g << 5) | b).to_bytes(2, 'little')
    (build / 'title_pal.bin').write_bytes(cram)
    esp = screen(424, 240)
    dist.mkdir(parents=True, exist_ok=True)
    (dist / TITLE_PCX).write_bytes(pcx8(esp))
    z80.save(build / 'title_z80.png')
    esp.save(build / 'title_esp.png')

    rows = sorted(slot)                   # строки прорези Z80: страница, адрес в окне #C000, цвет
    widths = {slot[y][1] - slot[y][0] + 1 for y in rows}
    x0s = {slot[y][0] for y in rows}
    assert len(widths) == 1 and len(x0s) == 1, (widths, x0s)
    width, x0 = widths.pop(), x0s.pop()
    table = []
    for y in rows:
        addr = 0xC000 + (y & 31) * 512 + x0
        table.append(f'#{TITLE_PAGE + (y >> 5):02X},#{addr & 255:02X},#{addr >> 8:02X},{slot[y][2]}')
    px_total = width // 3                 # Z80 закрашивает первую треть прорези
    at = [round(px_total * v / 72) for v in TITLE_SHARE]

    def share(n_bytes, lo, hi):           # доля полосы в начале каждой страницы файла (16 КБ)
        pages = (n_bytes + 0x3FFF) // 0x4000
        return ','.join(str(lo + (hi - lo) * i // pages) for i in range(pages))
    (build / 'title.inc').write_text(
        '; created by tools/package.py (заставка Q2), do not edit\n'
        f'TITLE_PAGE      equ #{TITLE_PAGE:02X}\nTITLE_ROWS      equ {len(rows)}\nTITLE_PX        equ {at[4]}\n'
        f'TITLE_AT_DIR    equ {at[0]}\nTITLE_AT_CORE   equ {at[1]}\n'
        f'TITLE_AT_APP    equ {at[2]}\nTITLE_AT_MODS   equ {at[3]}\n'
        f'        DEFINE TITLE_ROW_TABLE db {",".join(table)}\n'
        f'        DEFINE TITLE_CORE_MAP db {share(core_len, at[0], at[1])}\n'
        f'        DEFINE TITLE_APP_MAP db {share(elf_len, at[1], at[2])}\n', encoding='utf-8')
    return TITLE_PAGE


def run(args, cwd, env=None):
    result = subprocess.run([str(a) for a in args], cwd=cwd, env=env, capture_output=True)
    log = (result.stdout + result.stderr).decode('utf-8', errors='replace')
    if result.returncode != 0:
        raise SystemExit(f'{args[0]}: ошибка\n{log}')
    return log


def copy(src: Path, dst: Path) -> None:
    """Копия со временем оригинала (оно уходит в MOD_QUERY), но без «только чтение»: Gowin пишет
    bz_top.bin так, и следующая сборка не смогла бы его перезаписать или удалить."""
    if dst.exists():
        dst.chmod(0o644)
    shutil.copy2(src, dst)
    dst.chmod(0o644)


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> int:
    global STAGE, DIST
    ap = argparse.ArgumentParser()
    ap.add_argument('--core', type=Path, default=DEFAULT_CORE)
    ap.add_argument('--elf', type=Path, default=ROOT / 'build' / 'esp' / 'Q2.ELF')
    # горячий модуль (26.11.2026): по умолчанию — Q2HOT.ELF рядом с Q2.ELF (esp/build.ps1 кладёт его туда);
    # «-» — пакет без модуля
    ap.add_argument('--hot', default='')
    ap.add_argument('--dist', type=Path, default=DIST)
    ap.add_argument('--stage', type=Path, default=STAGE)
    ap.add_argument('--paks', default='PAK0.PAK,PAK1.PAK,PAK2.PAK')
    a = ap.parse_args()
    paks = [p.strip().upper() for p in a.paks.split(',') if p.strip()]
    data = paks + [TITLE_PCX]            # заставка ESP — файл данных рядом с pak (make_title)
    STAGE, DIST = a.stage, a.dist
    hot_src = None if a.hot == '-' else Path(a.hot) if a.hot else a.elf.parent / 'Q2HOT.ELF'
    if hot_src is not None and not hot_src.exists():
        if a.hot:
            raise SystemExit(f'нет {hot_src}')
        hot_src = None

    env = dict(os.environ, TMP=str(STAGE.parent), TEMP=str(STAGE.parent), SJASMPLUS=str(SJASM))
    shutil.rmtree(STAGE, ignore_errors=True)
    (STAGE / 'build').mkdir(parents=True)
    # исходники пакета: имена — как на карте (Q2.ELF, Q2.BIN), время файлов — как у оригиналов
    elf = STAGE / 'Q2.ELF'
    core = STAGE / 'Q2.BIN'
    copy(a.elf, elf)
    copy(a.core, core)
    mark = check_core(core.read_bytes())
    # горячий модуль — в SPG за ELF и ядром (ESP App SPG: аргумент «+МОДУЛЬ.ELF»), в ESP — после Q2.ELF
    hot = []
    if hot_src is not None:
        copy(hot_src, STAGE / 'Q2HOT.ELF')
        hot = ['+' + str(STAGE / 'Q2HOT.ELF')]

    run([sys.executable, FAT32 / 'build.py'], cwd=FAT32, env=env)          # драйвер FAT32 (third_party/fat32)
    print(run([sys.executable, SPG_SRC / 'prep.py', elf, core, *hot, *data, '--out', STAGE / 'build'],
              cwd=SPG_SRC, env=env).strip())
    # 01.12.2026: prep.py кладёт в стадию образы драйвера из копии VDAC4 (shared/fat32, коммит e728390) — их место
    # занимает наш, новее (third_party/fat32: запись серией CMD25, поиск места, каталог). Входы и адреса рабочей
    # страницы те же (README копии).
    for part in ('fat32.bin', 'fat32-work.bin'):
        shutil.copyfile(FAT32 / 'build' / part, STAGE / 'build' / part)
    # свой запускатель Q2 (28.11.2026): общий esp_app.asm + ввод Evo (launcher/esp_app.asm); app_dir.asm,
    # app_data.asm — из общего (--inc SPG_SRC)
    shutil.copyfile(LAUNCHER, STAGE / 'esp_app.asm')       # INCLUDE "build/…" — рядом
    title_page = make_title(STAGE / 'build', DIST, core.stat().st_size, elf.stat().st_size)
    run([SJASM, '--nologo', f'--inc={VDAC4_NET / "shared" / "z80"}', f'--inc={FAT32 / "include"}',
         f'--inc={SPG_SRC}', '--sym=build/esp_app.sym', 'esp_app.asm'], cwd=STAGE, env=env)
    spg_cwd = SPG_SRC / '_spg'
    spg_cwd.mkdir(exist_ok=True)
    # заставка — 9 блоков по странице с title_page (пути блоков в ini — от папки _spg)
    ini = STAGE / 'build' / 'spgbld.ini'
    blocks = ''.join(f'Block = #c000, #{title_page + i:02x}, '
                     + os.path.relpath(STAGE / 'build' / f'title{i}.bin', spg_cwd).replace(os.sep, '/') + '\n'
                     for i in range(9))
    # 29.11.2026: ядро, ELF и модули в SPG не кладутся — запускатель читает их из папки игры на карте (SendCard):
    # Wild Commander читает SPG целиком до запуска, и с ними заставка появлялась через секунды. Из блоков prep.py
    # остаются запускатель и драйвер FAT32.
    kept = [ln for ln in ini.read_text().splitlines()
            if not ln.startswith('Block') or re.search(r'/(esp_app|fat32[^/]*)\.bin\s*$', ln)]
    ini.write_text('\n'.join(kept).rstrip('\n') + '\n' + blocks)
    before = set(spg_cwd.iterdir())
    env_spg = dict(env, PATH=str(SPGBLD_DIR) + os.pathsep + env.get('PATH', ''))
    run([SPGBLD_DIR / 'spgbld.exe', '-b', STAGE / 'build' / 'spgbld.ini', STAGE / 'build' / 'Q2.SPG'],
        cwd=spg_cwd, env=env_spg)
    left = set(spg_cwd.iterdir()) - before
    if left:
        print('spgbld оставил в _spg:', ', '.join(p.name for p in left))

    DIST.mkdir(parents=True, exist_ok=True)
    # запускатель на карте — _Q2.SPG (25.11.2026, слово пользователя: с «_» он первый в списке файлов WC);
    # папку игры запускатель узнаёт по Q2.ELF, имя самого SPG ему не важно
    old_spg = DIST / 'Q2.SPG'
    if old_spg.exists():
        old_spg.unlink()
    names = [SPG_NAME, 'Q2.ELF', 'Q2.BIN', TITLE_PCX] + (['Q2HOT.ELF'] if hot else [])
    for name, src in ((SPG_NAME, STAGE / 'build' / 'Q2.SPG'), ('Q2.ELF', STAGE / 'Q2.ELF'), ('Q2.BIN', STAGE / 'Q2.BIN'),
                      ('Q2HOT.ELF', STAGE / 'Q2HOT.ELF')):
        if name in names:
            copy(src, DIST / name)
    if not hot and (DIST / 'Q2HOT.ELF').exists():
        (DIST / 'Q2HOT.ELF').unlink()
    lines = [f'{sha(DIST / n)}  {n}  {(DIST / n).stat().st_size}' for n in names]
    (DIST / 'SHA256.txt').write_bytes(('\n'.join(lines) + '\n').encode('ascii'))
    readme = f'''Quake 2 для VDAC4 (ZX Evolution + ESP32-S3 + Tang Nano 20K) — пакет для карты Evo

На карту Evo — в одну папку (любую, кроме корня), например GAMES/QUAKE2:
  _Q2.SPG  запускатель (его и запускать из Wild Commander; «_» — первым в списке)
  Q2.ELF   игра для ESP (запускатель читает её отсюда; по ней же узнаёт папку)
  Q2.BIN   ядро ПЛИС «бомж-3D» (запускатель читает его отсюда)
  ZXTITLE.PCX  стартовый экран ESP (без него запускатель не стартует: он в списке файлов данных)
  {"  ".join(paks)}   из папки baseq2 вашей копии Quake 2 (в пакет не входят)
{"""  Q2HOT.ELF  горячий код рендера во внутреннем ОЗУ ESP (без него игра идёт медленнее)
""" if hot else ""}
Нужно: прошивка ESP vdac4-0.1.170 или новее. На 0.1.164–0.1.169 первая загрузка ядра Q2.BIN, которого
ESP ещё не видела (новая версия ядра), роняет ESP — чёрный экран; исправлено в 0.1.170.
pak читается с карты Evo по ходу игры — загрузка уровня около минуты-полутора.

Быстрее — с флешки USB (OTG) у ESP, прошивка ESP vdac4-0.1.175 или новее: положите pak-файлы на флешку
сами (с ПК) в любую папку внутри /SYSTEM/CACHE, например /SYSTEM/CACHE/Q2 или /SYSTEM/CACHE/GAMES/QUAKE2.
Если там есть файл с тем же именем, игра читает его с флешки, а не с карты Evo. Все pak одной игры — в
одной папке: демо и полная версия не смешиваются, файл из другой папки не берётся. Ни игра, ни прошивка
на флешку ничего не копируют и не пишут. Откуда читается каждый файл — в журнале ESP («data file Q2/…»).

{"""Горячий код рендера (Q2HOT.ELF) запускатель шлёт в ESP вслед за Q2.ELF, прошивка кладёт его во
внутреннее ОЗУ (быстрее, чем из PSRAM). Не взяла (старая прошивка) — игра идёт и без него. В журнале ESP —
«q2: hot module: …».

""" if hot else ""}Управление: клавиатура PS/2 Evo (W/A/S/D — ход, Ctrl или левая кнопка мыши — огонь, пробел — прыжок,
C — присесть, Shift — бег, Esc — меню, ` — консоль, F6/F9 — быстрое сохранение и загрузка), мышь Kempston — обзор,
колесо — смена оружия, джойстик Kempston — как стрелки и огонь.

Сохранения и настройки запускатель пишет на карту Evo в папку игры: CONFIG.CFG, SAVE0.Q2S…SAVE15.Q2S, QUICK.Q2S
(и временный Q2SAVE.TMP во время записи). Запись сохранения — секунд 10–15. Выход из игры — пункт меню «Quit»
(после него — сброс Evo) или сразу сброс; настройки пишутся, когда закрывается меню.

Бордюр: синий — связь и передача, зелёный — игра работает (выход — сброс Evo, F12), красный — ошибка,
жёлтый — прошивка ESP старше 0.1.166.

Ядро: {mark}, {core.stat().st_size} байт. SHA-256 — SHA256.txt. С ядром 0.02 и новее кадры анимации
моделей лежат в SDRAM ядра (память ESP свободнее); со старым ядром игра держит их в памяти ESP, как раньше.
'''
    (DIST / 'README.txt').write_bytes(readme.replace('\n', '\r\n').encode('utf-8'))
    print('\n'.join(lines))
    print(f'пакет: {DIST}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
