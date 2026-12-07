# ki360: Killer Instinct and Killer Instinct 2 for the Xbox 360, from the player's own files. See README.md.
cmake_minimum_required(VERSION 3.25)
project(ki360 C CXX)

set(UC "${ULTRACOMBO_DIR}/src")
set(CHDR "${UC}/third_party/libchdr")

add_executable(KillerInstinct
	src/ki_main.c
	src/jit.c
	src/ki360_menu.cpp
	${IMGUI_DIR}/imgui.cpp
	${IMGUI_DIR}/imgui_draw.cpp
	${IMGUI_DIR}/imgui_tables.cpp
	${IMGUI_DIR}/imgui_widgets.cpp
	${UC}/cpu.c
	${UC}/disasm.c
	${UC}/mem.c
	${UC}/ide.c
	${UC}/dcs.c
	${UC}/adsp.c
	${UC}/rec.c
	${UC}/rec_none.c
	${UC}/game.c
	${UC}/adjust.c
	${UC}/game_ki1.c
	${UC}/game_ki2.c
	${UC}/third_party/libchdr_all.c
)
set_target_properties(KillerInstinct PROPERTIES C_STANDARD 17 C_EXTENSIONS ON CXX_STANDARD 17)
target_include_directories(KillerInstinct PRIVATE src ${UC} ${IMGUI_DIR}
	${CHDR}/include ${CHDR}/deps/lzma-26.02/include ${CHDR}/deps/miniz-3.1.2 ${CHDR}/deps/zstd-1.5.7)
target_compile_definitions(KillerInstinct PRIVATE KI_XBOX KI_JIT IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
target_compile_options(KillerInstinct PRIVATE -O2 -fno-strict-aliasing -ffp-contract=off -w)
# Writes KillerInstinct_shaders.h, with blit_vert, blit_frag, blit_sharp_frag, blit_cubic_frag, blit_scale3x_frag, ui_vert and ui_frag.
xsdk_add_shaders(KillerInstinct src/blit.vert src/blit.frag src/blit_sharp.frag src/blit_cubic.frag src/blit_scale3x.frag src/ui.vert src/ui.frag)
xsdk_add_xex(KillerInstinct NAME "Killer Instinct 360")
