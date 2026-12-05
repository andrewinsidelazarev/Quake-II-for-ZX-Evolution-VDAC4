# =====================================================================================================
# Компонент main модуля Q2.ELF: движок, игра и рендер Quake 2 (из E:\zx\Quake2\port) + платформа ESP.
# =====================================================================================================
# Три группы, как у q2esp.exe на ПК (measure/build.py): движок, игра, рендер ref_esp. У id это разные
# библиотеки; здесь — одна программа, поэтому:
#   GAME_HARD_LINKED, REF_HARD_LINKED — id сам убирает из игры и рендера запасные Sys_Error/Com_Printf;
#   одноимённые глобальные переменные (tools/symclash.py) у игры и рендера переименованы ключами;
#   q_shared.c и m_flash.c (есть и у игры) — одна копия, в движке.
# Рендер ref_esp — файлы, сделанные measure/patches/p06_ref_esp.py (build.ps1 кладёт их в
# build/esp/gen/ref_esp), плюс передний край gpu/front/bz_front.c с BZ_ONLY и BZ_ESP.
# Во все файлы Quake 2 подставляются compat.h (недостающая libc модуля) и measure/q2m.h (метки замера).

set(Q2 "${Q2_ROOT}/port")
if(DEFINED Q2_GEN)
    set(GEN "${Q2_GEN}")        # build.ps1 -Out: своя папка вывода
else()
    set(GEN "${Q2_ROOT}/build/esp/gen/ref_esp")
endif()

set(ENGINE
    client/cl_cin.c client/cl_ents.c client/cl_fx.c client/cl_input.c client/cl_inv.c client/cl_main.c
    client/cl_newfx.c client/cl_parse.c client/cl_pred.c client/cl_scrn.c client/cl_tent.c client/cl_view.c
    client/console.c client/keys.c client/menu.c client/qmenu.c client/snd_dma.c client/snd_mem.c
    client/snd_mix.c
    qcommon/cmd.c qcommon/cmodel.c qcommon/common.c qcommon/crc.c qcommon/cvar.c qcommon/files.c
    qcommon/md4.c qcommon/net_chan.c qcommon/pmove.c
    server/sv_ccmds.c server/sv_ents.c server/sv_game.c server/sv_init.c server/sv_main.c server/sv_send.c
    server/sv_user.c server/sv_world.c
    game/q_shared.c game/m_flash.c
    null/cd_null.c)
list(TRANSFORM ENGINE PREPEND "${Q2}/")

file(GLOB GAME "${Q2}/game/*.c")
list(REMOVE_ITEM GAME "${Q2}/game/q_shared.c" "${Q2}/game/m_flash.c")

file(GLOB REF "${GEN}/*.c")
list(APPEND REF "${Q2_ROOT}/gpu/front/bz_front.c" "${CMAKE_CURRENT_LIST_DIR}/swimp_esp.c")

# compat.c — сама замена libc: compat.h подключает себе сам, с Q2ESP_COMPAT_IMPL (без макросов-подмен);
# подставлять его ключом -include ей нельзя — макросы встали бы раньше её #define
# snddma_esp.c — вывод звука прошивки (pcm_write) вместо null/snddma_null.c (25.11.2026)
# evo_fs.c — файлы игры на карте Evo через запускатель Z80: сохранения, config.cfg (28.11.2026)
set(PLATFORM q2_app.c sys_esp.c vid_esp.c in_esp.c net_esp.c store_esp.c bz_link.c snddma_esp.c evo_fs.c)

idf_component_register(SRCS ${PLATFORM} compat.c ${ENGINE} ${GAME} ${REF}
                       INCLUDE_DIRS "." "${Q2_ROOT}/measure")

set(FORCE "-include;${CMAKE_CURRENT_LIST_DIR}/compat.h;-include;${Q2_ROOT}/measure/q2m.h")
# код id 1997 года: предупреждений сотни, ошибками их не считать; GCC 14+ по умолчанию считает ошибкой
# несовместимые указатели и неявные объявления — для кода id это прежние предупреждения (-fpermissive)
set(QUIET "-Wno-error;-w;-fpermissive;-Wno-incompatible-pointer-types;-Wno-int-conversion;-Wno-implicit-function-declaration;-Wno-implicit-int;-Wno-return-mismatch")

set_source_files_properties(${ENGINE} ${PLATFORM} PROPERTIES COMPILE_OPTIONS "${FORCE}")
# -fsingle-precision-constant (26.11.2026): литерал без f (0.5, 0.01, 1.0 / …) у id делает выражение float
# double, а у ESP32-S3 FPU только float — double считается программно (профиль Unreal NG: ~40 % времени кадра в
# __muldf3/__adddf3 из ПЗУ). Движку, рендеру и игре (физика) — литералы float.
set(SPC "-fsingle-precision-constant")
set_source_files_properties(${ENGINE} PROPERTIES COMPILE_OPTIONS "${FORCE};${QUIET};${SPC}")
set_source_files_properties(${GAME} PROPERTIES COMPILE_OPTIONS
    "${FORCE};${QUIET};${SPC};-Ddedicated=game_dedicated;-Dmaxclients=game_maxclients")
set_source_files_properties(${REF} PROPERTIES COMPILE_OPTIONS
    "${FORCE};${QUIET};${SPC};-Dvid_fullscreen=r_vid_fullscreen;-Dvid_gamma=r_vid_gamma;-DBZ_ONLY;-DBZ_ESP;-DBZ_TEX_RESIDENT;-I${GEN};-I${Q2}/ref_soft;-I${Q2_ROOT}/gpu/front;-I${Q2_ROOT}/gpu/model")

# NDEBUG — как у сборки ПК (measure/build.py): assert id выключены
# MAX_PARTICLES 3072 (у id 4096), CON_TEXTSIZE 8192 (у id 32768) — «диета» памяти, как у q2esp.exe на ПК
# (там поток сверен с ref_bz: demo1, demo2, бои base1 и city3 — кадр в кадр)
# Q2_SND_STORE — отсчёты звуков в хранилище SDRAM ядра (snd_mem.c, snd_mix.c), как у q2esp.exe на ПК
target_compile_definitions(${COMPONENT_LIB} PRIVATE C_ONLY NDEBUG GAME_HARD_LINKED REF_HARD_LINKED
                           MAX_PARTICLES=3072 CON_TEXTSIZE=8192 Q2_SND_STORE
                           Q2_ESP_TARGET)   # сборка для ESP (не ПК): Com_PageInMemory — пустая
# -fno-common: одноимённые глобальные переменные частей — ошибка связывания, а не тихое слияние
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu11 -O2 -fno-strict-aliasing -fwrapv -fno-common
                       -fstack-usage)

# Метка сборки в сохранениях (05.12.2026, port/game/q_shared.h: Q2_SAVE_ID) — хеш исходников модуля. В файлах
# сохранения id — смещения кода и данных игры внутри модуля: после пересборки они другие, и чужое сохранение
# роняло ESP (плата: возврат на base2 с записью уровня от прошлой сборки). Те же исходники — та же метка, и
# сохранения годны; любая правка — другая метка, и чужие сохранения не читаются (sv_ccmds.c). Считается при
# настройке (build.ps1 делает reconfigure каждый раз); ключ — только двум файлам сохранений.
file(GLOB_RECURSE Q2_ID_HDR "${Q2}/*.h" "${GEN}/*.h" "${CMAKE_CURRENT_LIST_DIR}/*.h" "${Q2_ROOT}/gpu/front/*.h")
set(Q2_ID_SRC ${ENGINE} ${GAME} ${REF} ${Q2_ID_HDR} "${Q2_ROOT}/measure/q2m.h" "${CMAKE_CURRENT_LIST_FILE}"
    "${CMAKE_CURRENT_LIST_DIR}/compat.c")
foreach(f IN LISTS PLATFORM)
    list(APPEND Q2_ID_SRC "${CMAKE_CURRENT_LIST_DIR}/${f}")
endforeach()
list(REMOVE_DUPLICATES Q2_ID_SRC)
list(SORT Q2_ID_SRC)
set(Q2_ID_SUMS "")
foreach(f IN LISTS Q2_ID_SRC)
    file(SHA1 "${f}" h)
    string(APPEND Q2_ID_SUMS "${h}")
endforeach()
string(SHA1 Q2_ID "${Q2_ID_SUMS}")
string(SUBSTRING "${Q2_ID}" 0 15 Q2_ID)
message(STATUS "Q2: метка сохранений ${Q2_ID}")
set_source_files_properties("${Q2}/game/g_save.c" "${Q2}/server/sv_ccmds.c" PROPERTIES
    COMPILE_DEFINITIONS "Q2_SAVE_ID=\"${Q2_ID}\"")
