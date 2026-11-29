; Запускатель Quake 2 (Q2.ELF) для ZX Evolution с TS-Conf и VDAC4: программа SPG.
;
; ОТКУДА (28.11.2026, пользователь: «Свой запускатель Q2»). Копия общего запускателя
; «ESP App SPG/esp_app.asm» (репозиторий VDAC4, коммит 2a9a0cb, 26.11.2026); app_dir.asm,
; app_data.asm, prep.py и shared/z80 берутся оттуда же как есть (tools/package.py). Отличие одно:
; пока игра идёт, программа не ждёт клавишу для выхода, а шлёт в ESP ввод Evo — команду 0x75
; [джойстик Kempston, кнопки мыши, X, Y, байты очереди PS/2] (SendKeys, как у DOOM VDAC4
; launcher/doom.asm; разбор — esp/main/in_esp.c). Выход из игры — сбросом Evo (F12).
; Второе отличие (28.11.2026, пользователь: «стартовый экран с прогресс-баром»): пока идёт передача,
; на экране — заставка Q2 с полосой: папка, ядро, ELF (по порциям), модули, файлы данных (TitleBar,
; TitleChunk; доли — build/title.inc). С 29.11.2026 («до включения ядра и после отличаться не должны») —
; та же картинка, что рисует ESP после включения ядра: TS-Conf 256 цветов 360×288 (весь кадр без бордюра)
; из 9 страниц SPG с TITLE_PAGE, палитра Q2 в CRAM; Z80 закрашивает первую треть полосы, ESP — остальное.
; Третье: файлы игры на карте Evo — сохранения и config.cfg (ServeFile, событие E5 от ESP, как у DOOM).
; Четвёртое (29.11.2026): ядро, ELF и модули — не в SPG, а файлами в папке игры на карте (SendCard): SPG
; маленький, Wild Commander запускает его сразу, и заставка появляется сразу; «build/app_cfg.inc» по-прежнему
; делает prep.py, но страницы APP_PAGE0, CORE_PAGE0 и длины оттуда не нужны.
;
; Дальше — описание общего запускателя (пункт 5 у Q2 другой — см. выше).
;
; Запускатель приложения ESP (ELF) для ZX Evolution с TS-Conf: программа SPG.
;
; Один исходник на все приложения: имя ELF, его длину и страницы задаёт сборка
; (build.bat → build/app_cfg.inc). ELF лежит в самом SPG — блоками по 16 КБ в
; страницах APP_PAGE0…, загрузчик SPG кладёт их в память.
;
; Порядок:
;   1. связь с ESP платы VDAC4 по SPI (shared/z80: zifi_link.asm, proto.asm);
;   2. MOD_QUERY: есть ли этот ELF (имя, длина, время) в кэше ESP; нет — MOD_PUT
;      кусками и MOD_COMMIT (ESP пишет его в свою flash — секунды). Если в SPG есть
;      ядро ПЛИС (build.bat ИМЯ.ELF ЯДРО.BIN, ESP 0.1.164+), оно идёт первым тем же
;      путём с флагом 2: ESP кладёт его на флешку USB (/cores) и в следующий раз годную
;      копию с карты не берёт; грузит ядро само приложение (core_load);
;   2б. дополнительные модули ELF (build.bat ИМЯ.ELF … +МОДУЛЬ.ELF, 26.11.2026): после
;      главного ELF тем же путём (флаг 0); приложение грузит их само (module_open_ex). ESP
;      модуль не взяла — запуск идёт дальше: приложение решает, как жить без него;
;   2а. файлы данных приложения с SD-карты Evo (build.bat ИМЯ.ELF … ДАННЫЕ, ESP 0.1.165+):
;      папку на карте программа находит сама (app_dir.asm), файлы читает драйвером FAT32 и
;      отдаёт ESP после ELF с флагом 4 — ESP хранит их на флешке USB (app_data.asm). Флешки
;      нет (ESP 0.1.166+) — файлы остаются на карте: пока приложение работает, программа
;      отвечает на запросы ESP кусками этих файлов (Data_Poll — во всех ожиданиях ниже);
;   3. монитор — на FT812: VCONFIG TS-Conf = #04 (это и есть M_SEL: пока он 1,
;      ядро FT812 в Tang держится);
;   4. APP_START — приложение работает (например, BOING.ELF рисует через FT812);
;   5. любая клавиша — APP_STOP, монитор — обратно на TS-Conf.
; Выход из SPG — кнопкой Reset (как у ZiFi): через 3 с после M_SEL = 0 Tang и так
; возвращает ядро TS-Config.
;
; Бордюр показывает, где программа: синий — связь и загрузка ELF, зелёный —
; приложение работает, красный — ошибка (нет ESP, ESP не взяла ELF, приложение
; не запустилось). С файлами данных ещё: голубой и белый попеременно — идёт файл
; данных, жёлтый — у ESP нет флешки USB, фиолетовый — на флешке нет места.
;
; Память. Без файлов данных: код и переменные — с #8000 (страница 2), стек — #5FFF,
; окно #C000 — страницы ELF и ядра по очереди. С файлами данных (как у DOOM VDAC4):
; окно #0000 — ОЗУ, страница FAT32_WORK_PAGE (буферы драйвера FAT32), окно #4000 —
; FAT32_PAGE (код драйвера), поэтому стек — в окне #8000 под #C000; окно #C000 — ещё и
; рабочая страница SCRATCH_PAGE (поиск папки, порция файла 8 КБ).

        device zxspectrum128
        DEFINE ZIFI_SPI                 ; канал до ESP — SPI платы VDAC4

VCONFIG         equ #00AF               ; TS-Conf: видеорежим; #04 — изображение FT812
VPAGE           equ #01AF               ; TS-Conf: страница экрана (заставка Q2 — TITLE_PAGE)
PAGE3           equ #13AF               ; TS-Conf: страница окна #C000
VID_FT812       equ #04
VID_ZX          equ #00
; заставка (29.11.2026): 256 цветов, 360×288 — весь кадр Evo без бордюра (как вывод ядра Q2 на экране)
VID_TITLE       equ #C2
GXOFFSL         equ #02AF               ; TS-Conf: сдвиг графики по X и Y (четыре регистра подряд)
TSCONFI         equ #06AF               ; TS-Conf: тайлы и спрайты (0 — выкл.)
FMADDR          equ #15AF               ; TS-Conf: окно записи в CRAM (#10 — с адреса #0000)

; CMD_MOD_QUERY…CMD_APP_STOP и RESP_* — из shared/z80/proto.asm

PUT_DATA        equ 1016                ; данных в одном MOD_PUT (кратно 8; + смещение — до 1024)
PAGE_BYTES      equ #4000

        INCLUDE "build/app_cfg.inc"     ; APP_NAME, APP_LEN, APP_TIME, APP_PAGE0; HAS_CORE, CORE_*
        INCLUDE "build/title.inc"       ; заставка Q2: TITLE_PAGE, ряд и доли полосы (tools/package.py)

        IFDEF HAS_DATA                  ; файлы данных: DATA_*, APP_STEM, FAT32_PAGE, SCRATCH_PAGE
        ; Файлы данных идут порциями DMA (быстрый путь MOD_PUT): драйвер канала — с блоками DMA.
        ; Страницы окон #8000 и #C000 DMA узнаёт из двух ячеек; у плагинов WC это ячейки WC
        ; (#6002, #6003), но в окне #4000 у SPG — драйвер FAT32, поэтому ячейки — свои.
        DEFINE ZIFI_SPI_DMA
WC_PAGE2        equ SpgPage2
WC_PAGE3        equ SpgPage3
        INCLUDE "fat32.inc"             ; входы драйвера FAT32 (shared/fat32/include)
        INCLUDE "filex.inc"             ; FAT32_FILEX: чтение и запись по смещению, переименование (файлы игры)
MEMCONFIG       equ #21AF               ; TS-Conf: что в окне #0000
MEM_W0_RAM      equ #0E                 ; окно #0000 — ОЗУ, страница из PAGE0, запись разрешена
PAGE0           equ #10AF               ; TS-Conf: страница окна #0000
PAGE1           equ #11AF               ; TS-Conf: страница окна #4000
DATA_STACK      equ #C000               ; стек — под окном #C000 (растёт вниз)
        ENDIF

        org #8000
Start:
        di
        IFDEF HAS_DATA
        ld sp,DATA_STACK
        ; Драйвер FAT32 — в окна #0000 и #4000 (страницы положил туда загрузчик SPG).
        ld bc,MEMCONFIG
        ld a,MEM_W0_RAM
        out (c),a
        ld bc,PAGE0
        ld a,FAT32_WORK_PAGE
        out (c),a
        ld bc,PAGE1
        ld a,FAT32_PAGE
        out (c),a
        ELSE
        ld sp,#5FFF
        ENDIF
        ld a,1                          ; синий бордюр: связь и загрузка
        out (#FE),a
        ; заставка Q2 (29.11.2026): та же картинка, что у ESP после включения ядра (tools/package.py,
        ; make_title) — 256 цветов 360×288 из страниц TITLE_PAGE…+8, палитра Q2 в CRAM: цвет 0 и 16…239
        ; (1…15 и 240…255 могут держать цвета ZX — для бордюра ошибки и экрана после выхода), плюс серые 8 и 12
        ; прорези ползунка. Полоса пуста.
        ld bc,FMADDR
        ld a,#10
        out (c),a
        ld hl,TitlePal
        ld de,#0000
        ld bc,2
        ldir
        ld hl,TitlePal+32
        ld de,#0000+32
        ld bc,(240-16)*2
        ldir
        ld hl,TitlePal+8*2              ; серые 8 и 12 — прорезь ползунка Q2 (полоса как у ESP)
        ld de,#0000+8*2
        ld bc,2
        ldir
        ld hl,TitlePal+12*2
        ld de,#0000+12*2
        ld bc,2
        ldir
        ld bc,FMADDR
        xor a
        out (c),a
        ld bc,TSCONFI
        out (c),a
        ld bc,GXOFFSL
        ld e,4
.goffs:
        out (c),a
        inc b
        dec e
        jr nz,.goffs
        ld bc,VPAGE
        ld a,TITLE_PAGE
        out (c),a
        ld bc,VCONFIG
        ld a,VID_TITLE
        out (c),a
        call ZiFi_Init
        jp c,Fail
        IFDEF HAS_DATA
        ; --- папка приложения на карте и файлы данных в ней — до передачи ядра и ELF:
        ; нет карты, папки или файла — ничего не передаётся (красный бордюр).
        call Data_Prepare
        jp c,Fail
        ld a,TITLE_AT_DIR
        call TitleBar
        ENDIF
        IFDEF HAS_CORE
        ; --- ядро ПЛИС с карты Evo (флаг 2, ESP 0.1.164+): первым, тем же путём, что ELF ----
        ld hl,TitleCoreMap
        ld (TitleMap),hl
        ld hl,CoreName
        ld a,2
        call SendCard
        jp c,Fail
        ld a,TITLE_AT_CORE
        call TitleBar
        ENDIF
        ld hl,TitleAppMap
        ld (TitleMap),hl
        ld hl,AppName
        xor a
        call SendCard
        jp c,Fail
        ld hl,0                         ; модули — без полосы по порциям
        ld (TitleMap),hl
        ld a,TITLE_AT_APP
        call TitleBar
        IFDEF HAS_MODS
        ; --- дополнительные модули ELF — после главного: отказ ESP запуск не останавливает
        call SendMods
        ld a,TITLE_AT_MODS
        call TitleBar
        ENDIF
        IFDEF HAS_DATA
        ; --- файлы данных — в ESP (флаг 4): годную копию на флешке ESP не берёт заново
        call Data_SendAll
        jp c,FailColor                  ; A — цвет: жёлтый, фиолетовый или красный
        ld a,TITLE_PX                   ; всё передано — доля Z80 полосы полная
        call TitleBar
        ENDIF
        ; --- монитор — FT812 ещё до запуска: M_SEL = 1 держит ядро FT812 в Tang, пока
        ; приложение переводит его туда (ft_open), — иначе через 3 с тишины при M_SEL = 0
        ; ядро ушло бы обратно в TS-Config. Не запустилось — Fail вернёт VCONFIG 0.
        ld bc,VCONFIG
        ld a,VID_FT812
        out (c),a
        ; --- APP_START: [имя, 0] ---------------------------------------------------
        ld hl,AppName
        ld bc,AppNameEnd-AppName
        ld a,CMD_APP_START
        call Proto_Send
        IFDEF HAS_DATA
        call WaitStart                  ; и запросы к файлам данных, что придут раньше ответа
        ELSE
        ld a,RESP_APP_START
        ld b,16
        call WaitLong
        ENDIF
        jp c,Fail
        ld a,(ProtoBuf)                 ; итог int8: 0 — работает
        or a
        jp nz,Fail

        ; --- игра идёт: запросы ESP к файлам данных и ввод Evo -----------------------
        ; Выхода по клавише нет (клавиши — игре): из Quake 2 выходят сбросом Evo (F12).
        ld a,4                          ; зелёный бордюр
        out (#FE),a
        ; ждать отпускания клавиши запуска не нужно: клавиши читает игра (Ps2Open сбросит очередь AVR),
        ; а запросы к файлам игры (E5) идут сразу — config.cfg игра читает при запуске
Run:
        ; Канал опрашивается всегда, а не только при файлах на учёте (Data_Poll): ESP отвечает
        ; на каждый пакет ввода (F5), и непрочитанные ответы забили бы её очередь.
        call Proto_Poll
        jr nc,.keys                     ; кадра нет
        IFDEF HAS_DATA
        cp EVT_DATA_READ
        jr nz,.not_data
        call Data_Serve                 ; запрос куска pak — обслужить (портит A)
        jr .keys
.not_data:
        cp #E7
        jr z,Quit                       ; игра вышла («Quit»): выгрузить приложение
        cp #E5
        call z,ServeFile                ; файл игры на карте (сохранение, config.cfg); F5 и прочее — мимо
        ENDIF
.keys:
        ld hl,KeyDivider
        dec (hl)
        jr nz,Run
        ld (hl),KEY_EVERY
        call SendKeys
        jr Run

; «Quit» в игре (событие E7, 28.11.2026): выгрузить приложение — прошивка вернёт Tang ядро TS-Config, — экран ZX,
; чёрный бордюр; дальше — сброс Evo (как у DOOM VDAC4).
Quit:
        ld a,CMD_APP_STOP
        call Proto_SendEmpty
        ld a,RESP_APP_STOP
        ld b,16
        call WaitLong
        ld bc,VPAGE
        ld a,5                          ; обычный экран ZX (страница 5), не заставка
        out (c),a
        ld bc,VCONFIG
        ld a,VID_ZX
        out (c),a
        xor a
        out (#FE),a
Halt:
        jr Halt

Fail:
        ld bc,VPAGE
        ld a,5                          ; экран ZX (страница 5), не заставка
        out (c),a
        ld bc,VCONFIG
        ld a,VID_ZX
        out (c),a
        ld a,2                          ; красный бордюр
        out (#FE),a
        jr Halt

        IFDEF HAS_DATA
; Ошибка со своим цветом бордюра A (файлы данных: нет флешки, нет места).
FailColor:
        ld e,a
        ld bc,VPAGE
        ld a,5                          ; экран ZX (страница 5), не заставка
        out (c),a
        ld bc,VCONFIG
        ld a,VID_ZX
        out (c),a
        ld a,e
        out (#FE),a
        jr Halt
        ENDIF

        IFDEF HAS_DATA
; Ответ на APP_START (не дольше 16 × 65535 опросов), а до него — запросы ESP к файлам данных:
; приложение читает их уже в start(), и его запрос приходит раньше ответа (WaitLong бы его
; выбросил, и ESP ждала бы 4 с до повтора). Выход: CF=0 — ответ в ProtoBuf.
WaitStart:
        ld b,16
.outer:
        push bc
        ld de,#FFFF
.inner:
        push de
        call Proto_Poll
        jr nc,.idle
        cp RESP_APP_START
        jr z,.got
        cp EVT_DATA_READ
        jr nz,.not_data
        call Data_Serve
        jr .idle
.not_data:
        cp #E5
        call z,ServeFile                ; файл игры (config.cfg читается уже при запуске)
.idle:
        pop de
        dec de
        ld a,d
        or e
        jr nz,.inner
        pop bc
        djnz .outer
        scf
        ret
.got:
        pop de
        pop bc
        or a
        ret
        ENDIF

; Ждать ответ A не дольше B × 65535 опросов. Выход: CF=0 — пришёл (ProtoBuf).
WaitLong:
        ld (WaitResp),a
.loop:
        push bc
        ld a,(WaitResp)
        ld de,#FFFF
        call Proto_WaitCmd
        pop bc
        ret nc
        djnz .loop
        scf
        ret

; Все клавиши отпущены. Приложение уже работает: запросы ESP к файлам данных — обслуживать.
WaitRelease:
        IFDEF DIAG_TRAIL
        ld hl,0
.loop:
        dec hl                          ; раз в 65536 опросов — метка «клавиша ещё нажата»
        ld a,h
        or l
        ld a,#4A
        call z,Trail
        ENDIF
        IFDEF HAS_DATA
        push hl
        call Data_Poll
        pop hl
        ENDIF
        xor a
        in a,(#FE)
        cpl
        and #1F
        IFDEF DIAG_TRAIL
        jr nz,.loop
        ELSE
        jr nz,WaitRelease
        ENDIF
        ret

        IFDEF DIAG_TRAIL
; Проверочная сборка (build.bat с ESP_APP_DIAG=1): метка A для FT_SEEN Tang (LINK 0x50,
; ядра 1.16+) — посылка FT812 «A 00 00», команда хоста без действия (#4A…#4E). Команда хоста
; без ACTIVE автопереход ядра не включает. Где Z80 — видно по `tang rd 50` в консоли ESP.
Trail:
        push bc
        ld c,a
        ld a,#07                        ; #77: выбран FT812, SD-карта — нет
        out (#77),a
        ld a,c
        out (#57),a
        xor a
        out (#57),a
        out (#57),a
        ld a,#03                        ; никто не выбран
        out (#77),a
        ld a,c
        pop bc
        ret
        ENDIF

; Файл игры с карты Evo (папка приложения) — в ESP (29.11.2026). Ядро, ELF и модули в SPG больше не лежат:
; Wild Commander читал SPG целиком (почти мегабайт) до запуска программы, и заставка появлялась через секунды;
; теперь SPG — запускатель, драйвер FAT32 и заставка, а файлы читаются уже при картинке, с полосой.
; Вход: HL — имя (ИМЯ.EXT, 0), A — флаги MOD_QUERY (0 — ELF, 2 — ядро ПЛИС).
; MOD_QUERY [флаги][длина LE32][время FAT LE32][имя, 0] — длина и время из записи каталога; ответ 0 — у ESP уже
; есть (передачи нет); 1 — файл порциями по 8 КБ с карты (Data_ReadNext, app_data.asm) кадрами MOD_PUT
; (Data_FramesPut) и MOD_COMMIT. Выход: CF=1 — файла нет на карте, ESP не ответила, не взяла или не положила.
SendCard:
        ld (CardName),hl
        ld (QueryBuf),a
        call MapScratch
        ld hl,AppDir
        call FAT32_SET_DIR_CLUSTER
        ld hl,(CardName)
        call FindName                   ; NZ — есть, запись — в FAT32_ENTRY
        scf
        ret z
        ld hl,FAT32_ENTRY+28            ; длина
        ld de,CardInfo
        ld bc,4
        ldir
        ld hl,FAT32_ENTRY+22            ; время, дата — как ждёт MOD_QUERY
        ld c,4
        ldir
        ld hl,FAT32_ENTRY+26            ; первый кластер, младшее слово
        ldi
        ldi
        ld hl,FAT32_ENTRY+20            ; старшее (верхние 4 разряда — не номер)
        ld a,(hl)
        ld (de),a
        inc hl
        inc de
        ld a,(hl)
        and #0F
        ld (de),a
        ld hl,CardInfo                  ; длина и время — подряд
        ld de,QueryBuf+1
        ld bc,8
        ldir
        ld hl,(CardName)
.name:
        ld a,(hl)
        ld (de),a
        inc hl
        inc de
        or a
        jr nz,.name
        ex de,hl
        ld de,QueryBuf
        or a
        sbc hl,de
        ld b,h
        ld c,l
        ld hl,QueryBuf
        ld a,CMD_MOD_QUERY
        call Proto_Send
        ld a,RESP_MOD_QUERY
        ld b,8
        call WaitLong
        ret c
        ld a,(ProtoBuf)
        or a
        ret z                           ; 0 — уже есть: передачи нет
        cp 1
        scf
        ret nz                          ; 2 — нет места, 3 — плохое имя
        ; --- файл с начала: осталось — вся длина, смещение 0, первый кластер, сектор 0 ----
        ld hl,CardInfo
        ld de,DataLeft
        ld bc,4
        ldir
        ld hl,CardInfo+8
        ld de,ScanCluster
        ld c,4
        ldir
        xor a
        ld (ScanSector),a
        ld (ScanFatValid),a
        ld hl,0
        ld (DataOffset),hl
        ld (DataOffset+2),hl
.next:
        call MapScratch
        call Data_ReadNext              ; порция до 8 КБ — в DATA_BUF
        ret c
        ld hl,(ChunkLen)
        ld a,h
        or l
        jr z,.commit                    ; файл прочитан весь
        ld hl,(DataOffset)              ; полоса заставки — по смещению порции
        ld (PutOffset),hl
        ld hl,(DataOffset+2)
        ld (PutOffset+2),hl
        call TitleChunk
        call Data_FramesPut             ; кадрами MOD_PUT по 1016 байтов, на каждый — ответ
        ret c
        jr .next
.commit:
        ld a,CMD_MOD_COMMIT
        call Proto_SendEmpty
        ld a,RESP_MOD_COMMIT
        ld b,64                         ; запись во flash ESP или на флешку — до десятков секунд
        call WaitLong
        ret c
        ld a,(ProtoBuf)
        or a
        scf
        ret z                           ; 0 — не положила
        or a
        ret

CardName:       dw 0
CardInfo:       ds 12                   ; длина, время FAT, первый кластер (по 4) — как DataInfo

        IFDEF HAS_MODS
; Модули из таблицы ModFiles (build/app_mods.inc: MOD_COUNT описаний по 14 байт — флаги, …, +10 — адрес имени)
; — по очереди с карты (SendCard). Модуля нет на карте или ESP его не взяла — следующий всё равно идёт:
; приложение проверит само (Q2HOT.ELF: без него игра идёт, только медленнее).
SendMods:
        ld ix,ModFiles
        ld b,MOD_COUNT
.next:
        push bc
        push ix
        ld l,(ix+10)
        ld h,(ix+11)
        ld a,(ix+0)
        call SendCard
        pop ix
        ld bc,14
        add ix,bc
        pop bc
        djnz .next
        ret
        ENDIF

; BC = min(HL, BC) без знака.
MinHlBc:
        push hl
        or a
        sbc hl,bc
        pop hl
        ret nc                          ; HL ≥ BC — BC
        ld b,h
        ld c,l
        ret

; Имена файлов игры на карте (SendCard)
        IFDEF HAS_CORE
CoreName:       CORE_NAME
        ENDIF
AppName:        APP_NAME
AppNameEnd:
        IFDEF HAS_MODS
        INCLUDE "build/app_mods.inc"    ; ModFiles и имена модулей (prep.py)
        ENDIF
; --- ввод Evo -> ESP (28.11.2026; из DOOM VDAC4 launcher/doom.asm, SendKeys и Ps2Open) ------------
; Клавиатура — только очередь скан-кодов PS/2 (набор 2) контроллера AVR Evo; матрица ZX не
; читается (на ней Esc нет). Регистры Gluk: #EFF7 = #80 открывает их (чип общий с часами —
; поэтому на каждый опрос), #DFF7 — номер, #BFF7 — данные. Первый опрос включает очередь:
; #0C = 1 (сброс буфера), #F0 = 2 (приём с клавиатуры). Дальше #F0 — очередной байт: 0 — пусто,
; #FF — переполнение очереди, иначе код с префиксами E0 и F0. Байты уходят как есть, разбор —
; в Q2.ELF (esp/main/in_esp.c).
; 75 [джойстик Kempston, кнопки мыши, X мыши, Y мыши, байты PS/2 — 0..PS2_DRAIN].
PS2_DRAIN       equ 24                  ; за опрос не больше: очередь AVR — 16 байт
KEY_EVERY       equ 0                   ; пакет ввода — раз в 256 оборотов Run (0 = 256), как у DOOM
SendKeys:
        ld hl,KeyBuf
        in a,(#1F)                      ; джойстик Kempston; #FF — его нет
        cp #FF
        jr nz,.kempston
        xor a
.kempston:
        and 31
        ld (hl),a
        ; Мышь Kempston (AVR Evo, PS/2): #FADF — кнопки (бит 0 левая, 1 правая, 2 средняя,
        ; нажатая — 0; биты 7–4 — колесо), #FBDF — X (растёт вправо), #FFDF — Y (растёт
        ; вверх). X и Y — счётчики по модулю 256, без мыши все три порта дают #FF. Байты
        ; уходят как есть: разность с прошлым пакетом считает ESP.
        inc hl
        ld bc,#FADF
        in a,(c)
        ld (hl),a
        inc hl
        inc b                           ; #FBDF
        in a,(c)
        ld (hl),a
        inc hl
        ld b,#FF                        ; #FFDF
        in a,(c)
        ld (hl),a
        inc hl
        call Ps2Open
        ld e,PS2_DRAIN
.drain:
        in a,(c)
        or a
        jr z,.send                      ; очередь пуста
        ld (hl),a
        inc hl
        dec e
        jr nz,.drain
.send:
        ld de,KeyBuf
        or a
        sbc hl,de
        ld b,h
        ld c,l
        ld hl,KeyBuf
        ld a,#75
        jp Proto_Send                   ; ответ F5 разбирает Run (мимо)

; Очередь PS/2 AVR: открыть регистры Gluk, в первый раз — сброс буфера и приём с клавиатуры.
; Выход: BC = #BFF7, выбран #F0 — IN A,(C) даёт очередной байт (0 — пусто). HL, DE не портит.
Ps2Open:
        ld bc,#EFF7
        ld a,#80
        out (c),a
        ld a,(Ps2Ready)
        or a
        jr nz,.queue
        inc a
        ld (Ps2Ready),a
        ld b,#DF
        ld a,#0C
        out (c),a
        ld b,#BF
        ld a,1                          ; сброс буфера
        out (c),a
        ld b,#DF
        ld a,#F0
        out (c),a
        ld b,#BF
        ld a,2                          ; приём с клавиатуры
        out (c),a
.queue:
        ld b,#DF
        ld a,#F0
        out (c),a
        ld b,#BF
        ret

        IFDEF HAS_DATA
; --- файлы игры на карте Evo (28.11.2026; из DOOM VDAC4 launcher/files.asm) ---------------------
; Сохранения и config.cfg Quake 2: ESP шлёт событие E5, программа делает операцию драйвером FAT32 в папке
; игры (AppDir) и отвечает 74. Отличия от DOOM: папка — AppDir; не запрос — без остановки; запись не
; сбрасывает FAT на карту (Q2.ELF зовёт операцию 6 в конце файла — сотни операций по 960 байт).
; E5 [seq16,op,name13,other13,offset32,count16] — только заголовок, 35 байт.
; Запись: 76 [seq16,offset16] -> F6 [seq16,ok8,offset16,count16,data] — порции до 248 байт (кадр к Z80
; не больше 256 байт), всего до 960 байт данных.
; Результат: 74 [seq16,status8,count16,size32,data]. Имена — относительно AppDir (папка игры).
; 0 stat, 1 read, 2 create/truncate, 3 write, 4 replace/rename, 5 delete, 6 sync.
ServeFile:
        ld hl,(ProtoRxLen)
        ld de,35
        or a
        sbc hl,de
        ret c                           ; не запрос — мимо (ответить некому)
        ld hl,AppDir                    ; имена — в папке игры
        call FAT32_SET_DIR_CLUSTER
        ld hl,PutBuf
        ld de,PutBuf+1
        ld bc,8
        ld (hl),0
        ldir
        ld hl,(ProtoBuf)
        ld (PutBuf),hl
        ; Старый ELF присылал данные в E5. Такой запрос отвергается до операций с файлом.
        ld hl,(ProtoRxLen)
        ld de,35
        or a
        sbc hl,de
        jp nz,.invalid
        ld hl,ProtoBuf+3
        ld de,FileName+1
        ld bc,13
        ldir
        ld hl,ProtoBuf+16
        ld de,OtherName+1
        ld bc,13
        ldir
        ld hl,FileFx
        ld de,FileFx+1
        ld bc,31
        ld (hl),0
        ldir
        ld a,32
        ld (FileFx),a
        ld a,1
        ld (FileFx+1),a
        ld hl,ProtoBuf+29
        ld de,FileFx+4
        ld bc,6
        ldir                   ; offset copied; count put separately below
        ld hl,(ProtoBuf+33)
        ld (FileFx+10),hl
        ld (FileCount),hl
        ld de,961
        or a
        sbc hl,de
        jp nc,.invalid
        ld a,(ProtoBuf+2)
        ld (FileOp),a
        cp 7
        jp nc,.invalid
        cp 6
        jp z,.sync
        cp 5
        jp z,.delete
        cp 4
        jp z,.rename
        ld hl,FileName
        call FAT32_FIND
        jp c,.error
        jr nz,.exists
        ld a,(FileOp)
        cp 2
        jr z,.create
        ld a,#19
        jp .error
.create:
        ld hl,FileName+1
        ld de,CreateName+5
        ld bc,13
        ldir
        ld hl,CreateName
        call FAT32_CREATE
        jp nz,.error
        jp .sync
.exists:
        ld (PutBuf+5),hl
        ld (PutBuf+7),de
        ld a,(FileOp)
        or a
        jp z,.ok
        cp 2
        jp z,.truncate
        cp 1
        jp z,.read
        cp 3
        jp nz,.invalid
        ; Данные записи — ответами F6 на команду 76: очередь событий ESP вмещает лишь 63 байта,
        ; а кадр к Z80 — не больше 256 байт (аппаратная очередь ZiFi; кадр ~1 КБ на плате терялся
        ; целиком — 0.1.8). Порции до PIECE байт, как NET_CHUNK у ZiFi SPG, собираются в PutBuf+9;
        ; WRITE_AT — только когда собран и проверен весь блок, ошибка или чужой seq файл не меняют.
        ld hl,0
        ld (PullAt),hl
.pull:
        ld hl,(PullAt)
        ld de,(FileCount)
        or a
        sbc hl,de
        jp nc,.pulled                   ; собрано всё
        ld a,PULL_TRIES
        ld (PullTries),a
.pull_try:
        ld hl,(PutBuf)                  ; 76 [seq, смещение]
        ld (PullReq),hl
        ld hl,(PullAt)
        ld (PullReq+2),hl
        ld hl,PullReq
        ld bc,4
        ld a,#76
        call Proto_Send
.pull_wait:
        ld a,#F6
        ld b,1
        call WaitLong
        jr nc,.pull_got
        ld hl,PullTries                 ; кадр не дошёл — переспросить ту же порцию
        dec (hl)
        jr nz,.pull_try
        jp .invalid
.pull_stale:
        ld hl,PullTries                 ; запоздавший ответ на прежний запрос — ждать свой
        dec (hl)
        jr nz,.pull_wait
        jp .invalid
.pull_got:
        ld hl,(ProtoBuf)                ; F6 [seq, 1, смещение, число, данные]
        ld de,(PutBuf)
        or a
        sbc hl,de
        jr nz,.pull_stale               ; чужой seq — ответ прежней операции
        ld a,(ProtoBuf+2)
        cp 1
        jp nz,.invalid
        ld hl,(ProtoBuf+3)
        ld de,(PullAt)
        or a
        sbc hl,de
        jr c,.pull_stale                ; дубликат уже собранной порции
        jp nz,.invalid
        ld hl,(FileCount)               ; число — min(PIECE, сколько осталось)
        ld de,(PullAt)
        or a
        sbc hl,de
        ld de,PIECE
        or a
        sbc hl,de
        jr c,.pull_last
        ld hl,PIECE
        jr .pull_want
.pull_last:
        add hl,de
.pull_want:
        ld (PullLen),hl
        ld de,(ProtoBuf+5)
        or a
        sbc hl,de
        jp nz,.invalid
        ld hl,(ProtoRxLen)
        ld de,7
        or a
        sbc hl,de
        ld de,(PullLen)
        or a
        sbc hl,de
        jp nz,.invalid
        ld hl,PutBuf+9
        ld de,(PullAt)
        add hl,de
        ex de,hl
        ld hl,ProtoBuf+7
        ld bc,(PullLen)
        ldir
        ld hl,(PullAt)
        ld de,(PullLen)
        add hl,de
        ld (PullAt),hl
        jp .pull
.pulled:
        ld hl,PutBuf+9
        ld (FileFx+8),hl
        ld a,2
        jr .transfer
.read:
        ld hl,PutBuf+9
        ld (FileFx+8),hl
        ld a,1
.transfer:
        ld (FileFx+2),a
        ld hl,FileFx
        call FAT32_FILEX
        jp nz,.error
        ld hl,(FileFx+24)
        ld de,(FileCount)
        or a
        sbc hl,de
        jr nz,.invalid
        ld a,(FileOp)
        cp 3
        jr z,.ok                        ; запись: FAT на карту — одной операцией 6 в конце файла
        cp 1
        jr nz,.sync
        ld (PutBuf+3),de
        jr .ok
.truncate:
        ld a,3
        ld (FileFx+2),a
        ld hl,FileFx
        call FAT32_FILEX
        jr nz,.error
        jr .sync
.rename:
        ld a,5
        ld (FileFx+2),a
        ld a,FILEX_FLAG_REPLACE+FILEX_FLAG_CURRENT_DIR
        ld (FileFx+3),a
        ld hl,FileName
        ld (FileFx+8),hl
        ld hl,OtherName
        ld (FileFx+12),hl
        ld hl,14
        ld (FileFx+10),hl
        ld (FileFx+14),hl
        ld hl,FileFx
        call FAT32_FILEX
        jr nz,.error
        jr .sync
.delete:
        ld hl,FileName
        call FAT32_DELETE
        jr nz,.error
.sync:
        call FAT32_SYNC
        jr nz,.error
.ok:
        xor a
        jr .answer
.invalid:
        ld a,#10
.error:
        or a
        jr nz,.answer
        inc a
.answer:
        ld (PutBuf+2),a
        ld bc,(PutBuf+3)
        ld hl,9
        add hl,bc
        ld b,h
        ld c,l
        ld hl,PutBuf
        ld a,#74
        call Proto_Send
        xor a
        ret
; 29.11.2026: 248 → 56 — кадр F6 63 байта: от 64 байт общий драйвер (ZIFI_SPI_DMA) переносит кадр DMA, и на
; плате на первом F6 в 255 байт запускатель встал (ввод пропал). Тот же предел — FS_PIECE в esp/main/evo_fs.c.
PIECE equ 56                            ; данных в одном F6 (кадр 63 байта)
PULL_TRIES equ 3                        ; попыток на порцию
PullAt: dw 0                            ; сколько байт блока уже собрано
PullLen: dw 0
PullTries: db 0
PullReq: ds 4
FileOp: db 0
FileCount: dw 0
FileName: db 0
        ds 13
OtherName: db 0
        ds 13
CreateName: db #20
        dd 0
        ds 13
FileFx: ds 32
        ENDIF

; --- заставка Q2 (28.11.2026; 29.11 — 256 цветов, как у ESP) ----------------------------------
; Полоса — TITLE_ROWS строк точек (TitleRows: страница, адрес в окне #C000, цвет строки); Z80 закрашивает
; первые TITLE_PX точек (треть полосы), остальное — ESP тем же видом (cl_scrn.c, SCR_DrawTitle).
; TitleBar: A — сколько точек должно быть закрашено; красит от TitleDone до A (полоса не убывает).
; Окно #C000 на миг — страница заставки, потом снова SpgPage3: туда DMA берёт порции файлов данных
; (SendCard сам ставит рабочую страницу перед следующей порцией). Портит AF, BC, DE, HL.
TitleBar:
        cp TITLE_PX+1                   ; не дальше доли Z80 (файл на карте длиннее, чем при сборке, — таблица долей короче)
        jr c,.fits
        ld a,TITLE_PX
.fits:
        ld hl,TitleDone
        cp (hl)
        ret c
        ret z
        ld e,(hl)
        ld (hl),a
        sub e
        ld (TitleCount),a               ; сколько точек докрасить в каждой строке
        ld d,0                          ; DE — с какой точки полосы
        push ix
        ld ix,TitleRows
        ld a,TITLE_ROWS
.row:
        push af
        ld a,(ix+0)                     ; страница строки
        ld bc,PAGE3
        out (c),a
        ld l,(ix+1)
        ld h,(ix+2)
        add hl,de
        ld a,(TitleCount)
        ld b,a
        ld a,(ix+3)                     ; цвет строки
.px:
        ld (hl),a
        inc hl
        djnz .px
        ld bc,4
        add ix,bc
        pop af
        dec a
        jr nz,.row
        pop ix
        IFDEF HAS_DATA
        ld a,(SpgPage3)
        ld bc,PAGE3
        out (c),a
        ENDIF
        ret

; Порция SendCard: страница файла (смещение >> 14) — индекс в таблице долей (TitleMap; 0 — нет).
TitleChunk:
        ld hl,(TitleMap)
        ld a,h
        or l
        ret z
        ld a,(PutOffset+1)
        rlca
        rlca
        and 3
        ld e,a
        ld a,(PutOffset+2)
        add a,a
        add a,a
        or e
        ld e,a
        ld d,0
        add hl,de
        ld a,(hl)
        jp TitleBar

TitleDone:      db 0                    ; точек полосы закрашено
TitleCount:     db 0
TitleRows:      TITLE_ROW_TABLE         ; строки полосы (tools/package.py)
TitlePal:       incbin "build/title_pal.bin"    ; палитра Q2 в формате CRAM, цвета 0…239
TitleMap:       dw 0                    ; доли полосы по страницам текущего файла
TitleCoreMap:   TITLE_CORE_MAP
TitleAppMap:    TITLE_APP_MAP

KeyDivider:     db 1                    ; первый пакет ввода — сразу
Ps2Ready:       db 0
KeyBuf:         ds 4+PS2_DRAIN

; Текущий файл SendFile — в том же порядке, что описания
FileFlags:      db 0
FileLen:        ds 4
FileTime:       ds 4
FilePage0:      db 0
FileNamePtr:    dw 0
FileNameLen:    dw 0
FileDescEnd:
WaitResp:       db 0
PutOffset:      ds 4
PutSrc:         dw 0
PutLen:         dw 0
QueryBuf:       ds 32
PutBuf:         ds PUT_DATA+4

        IFDEF HAS_DATA
SpgPage2:       db 2                    ; страница окна #8000 — код SPG (Block … 2)
SpgPage3:       db 0                    ; страница окна #C000 для DMA (MapScratch)
        INCLUDE "app_dir.asm"           ; папка приложения на карте: path.cfg ESP, поиск
        INCLUDE "app_data.asm"          ; файлы данных: MOD_QUERY с флагом 4, порции DMA
        ENDIF
        INCLUDE "zifi_link.asm"
        INCLUDE "proto.asm"
CodeEnd:
        IFDEF HAS_DATA
        ASSERT CodeEnd <= DATA_STACK-256    ; под стек — не меньше 256 байтов
        ENDIF

        SAVEBIN "build/esp_app.bin",Start,CodeEnd-Start
