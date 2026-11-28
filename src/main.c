/*
 * Plok — desktop host shim.
 *
 * Identity and hooks, nothing else. The host itself is the framework's
 * (snesrecomp/runner/src/desktop/host_main.h): the pre-boot launcher, ROM
 * resolution and digest checks, config.ini and keybinds.ini, the window and
 * the SDL / OpenGL presenters, audio, gamepads, the in-game save-state
 * browser and rewind filmstrip, the OSD, the pacing clock, crash handlers and
 * the post-mortem report, mod packages, Generate & rebuild, and the netplay
 * barrier when the project is built with it. A fix there reaches this
 * project on a submodule pull; nothing in this file needs to change for it.
 *
 * This file used to BE the host -- a ~700-line copy made at scaffold time --
 * so every project scaffolded before a fix kept the bug. Two ports of the
 * same game, a week apart, had different hosts.
 *
 * Nothing here ever ships a ROM. The player supplies one; the host makes
 * that easy (launcher, then positional argument, then a copy beside the
 * executable, then the rom.cfg cache, then a file picker) and checks what it
 * is handed against the digests in rom_identity.txt.
 *
 * Grow this file only with what is specific to THIS title: a custom
 * presenter (prepare_frame / draw_frame), an SPC player, a pacing rule
 * (keep_pacing_debt), a Mods provider. See SnesDesktopHostGame for the
 * complete list of hooks and what each is for.
 */

#include "host_main.h"
#include "game_rtl.h"
#include "common_rtl.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "snesrecomp_rom_identity.h"  /* generated from rom_identity.txt */

#ifndef __ANDROID__
#define SDL_MAIN_HANDLED 1
#endif
#include "desktop/sdl_compat.h"
#ifdef __ANDROID__
/* SDLActivity loads libmain.so and dlsyms its SDL_main. */
#define main SDL_main
#endif

#ifndef SNES_GAME_VERSION
#define SNES_GAME_VERSION "dev"
#endif

#include "snes/ppu.h"
#include "snes/ws_shadow.h"
#include "snes/interp_bridge.h"
#include "desktop/config.h"
#include "desktop/display_aspect.h"
#include "plok_menu.h"
#include "recomp_launcher.h"
static inline int PW(int a) { return g_ram[a] | (g_ram[a + 1] << 8); }
/* BG1 map in WRAM: 256 entries per row, rows 0x200 bytes apart, 16x16 tiles. */
static WsShadowSource PlokBg1Provider(void *ctx, uint32_t tx, uint32_t ty, uint16_t *entry)
{
    (void)ctx;
    /* world Y is published +512 px (32 rows) so rows above the map stay positive */
    if (tx >= 256 || ty < 32 || ty - 32 >= 63) return kWsShadowMiss;
    uint32_t a = 0x5400 + (ty - 32) * 0x200 + tx * 2;
    *entry = (uint16_t)(g_ram[a] | (g_ram[a + 1] << 8));
    return kWsShadowExact;
}
static int g_wsL, g_wsR;
/* Actor cull window: the sprite builder ($00:A33x flipped / $00:A3B9 normal)
 * emits an actor only when its screen X is in [-64,255]. Widen to live margins. */
typedef struct { uint32_t pc, on, x9, cull; } PlokCullSite;
static const PlokCullSite kCull[] = {
    {0x00A330, 0x00A33D, 0x00A33A, 0x00A314},
    {0x00A3B9, 0x00A3C6, 0x00A3C3, 0x00A3A6},
};
static void PlokCullHook(CpuState *cpu, uint32_t pc)
{
    for (unsigned i = 0; i < sizeof kCull / sizeof kCull[0]; i++) {
        if (kCull[i].pc != pc) continue;
        int x = (int16_t)cpu->A;
        uint32_t t;
        if ((uint16_t)x < 0x100) t = kCull[i].on;
        else if (x >= 0 ? x < 256 + g_wsR + 16 : x >= -(64 + g_wsL + 16)) t = kCull[i].x9;
        else t = kCull[i].cull;
        cpu->_flag_C = (t == kCull[i].x9);
        interp_bridge_pre_opcode_redirect(t);
        return;
    }
}
/* Does the WRAM map describe what the BG1 ring shows? Level 1 streams the ring
 * from $7E:5400 with column = ring col + $6E and row = ring row + ($70-18);
 * other levels may not, and then the margin terrain would be garbage. Returns
 * matching percent of the non-empty ring cells that map to a valid map cell. */
static int PlokMapMatchPct(void)
{
    if (!g_ppu) return 0;
    int tot = 0, ok = 0, c0 = PW(0x6E), r0 = (int)(int16_t)PW(0x70) - 18;
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            uint16_t e = g_ppu->vram[(0x5400 + y * 32 + x) & 0x7FFF];
            if (!e) continue;
            int mr = y + r0, mc = x + c0;
            if (mr < 0 || mr >= 63 || mc < 0 || mc >= 256) continue;
            tot++;
            if (PW(0x5400 + mr * 0x200 + mc * 2) == e) ok++;
        }
    return tot < 8 ? -1 : ok * 100 / tot;
}
static void PlokBeginFrame(unsigned n)
{
    PlokMenu_ApplyEdges();
    static int hooked;
    if (!hooked) {
        hooked = 1;
        for (unsigned i = 0; i < sizeof kCull / sizeof kCull[0]; i++)
            interp_bridge_add_pre_opcode_hook(kCull[i].pc, PlokCullHook);
    }
    (void)n;
    if (g_ppu) {
        int cam = PW(0x6A), lo = PW(0x58), hi = PW(0x5A);
        int play = PW(0x06) == 0x0692 && hi > lo && cam >= lo && cam <= hi && hi - lo < 0x2000;
        /* Terrain margins need the WRAM map to describe the BG1 ring. Verify it
         * (level 1 does; others may not) and fall back to the authentic 4:3
         * picture where it does not, instead of showing garbage. */
        static int st, good, bad;   /* st: 0 unknown, 1 map ok, 2 map unusable */
        if (!play) { st = 0; good = bad = 0; }
        else {
            int pct = PlokMapMatchPct();
            if (pct >= 90) { good++; bad = 0; } else if (pct >= 0) { bad++; good = 0; }
            if (good >= 8) st = 1; else if (bad >= 20) st = 2;
        }
        if (st != 1) play = 0;
        int l = play ? cam - lo : 0, r = play ? hi - cam : 0;
        if (PlokMenu_BlackEdges()) l = r = 0;   /* BLACK: plain 4:3 picture */
        int hud = play && PlokMenu_HudCorners() && !PlokMenu_BlackEdges();
        PpuSetWidescreenViewAnchor(g_ppu, true);
        PpuSetExtraSideSpace(g_ppu, l, r, 0);
        if (play) {
            int h0 = g_ppu->hScroll[0], v0 = g_ppu->vScroll[0];
            int x0 = h0 + 16 * PW(0x6E);
            /* VRAM ring row r holds map row r + ($70 - 18); ring column c holds map column c + $6E. */
            int y0 = v0 + 16 * ((int)(int16_t)PW(0x70) - 18) + 512;
            if (y0 < 0) y0 = 0;
            WsShadowSetWorld(0, (uint32_t)x0, (uint32_t)y0);
            WsShadowSetScroll(0, (uint32_t)h0, (uint32_t)v0);
            WsShadowSetWorldProvider(0, PlokBg1Provider, NULL, false);
            WsShadowSetBlankTile(0, 0);
            WsShadowFrame(g_ppu);
            PpuSetWidescreenLayerMirror(g_ppu, 0x02);
            PpuSetWidescreenLayerClamp(g_ppu, 0x04);
            /* HUD (BG3): score + health bar pin to the left corner, lives to the right;
             * only those two row bands move, so centred text (stage cards) is untouched. */
            PpuSetWidescreenHudSplit(g_ppu, hud ? 46 : 0, 120, 170);
            PpuSetWidescreenHudBottomBand(g_ppu, hud ? 196 : 0, hud ? 218 : 0);
            PpuSetWidescreenHudAlwaysVisible(g_ppu, hud != 0);
        } else {
            PpuSetWidescreenHudSplit(g_ppu, 0, 0, 0);
            PpuSetWidescreenHudBottomBand(g_ppu, 0, 0);
            PpuSetWidescreenHudAlwaysVisible(g_ppu, false);
            WsShadowReset();
            PpuSetWidescreenLayerClamp(g_ppu, 0x0F); PpuSetWidescreenLayerMirror(g_ppu, 0x00);
        }
        if (g_ppu->renderBuffer) memset(g_ppu->renderBuffer, 0, (size_t)g_ppu->renderPitch * 224);
        if (PlokMenu_WideActors() && !PlokMenu_BlackEdges()) { g_wsL = g_ppu->extraLeftCur; g_wsR = g_ppu->extraRightCur; }
        else g_wsL = g_wsR = -16;   /* original window [-64,255] */
    }
}

static void PlokPrepareFrame(int dw, int dh, int *w, int *h)
{
    *h = 224; *w = 256;
    if (PlokMenu_AspectMode() == kPlokAspect_4x3 || dw <= 0 || dh <= 0) return;
    double a = PlokMenu_FixedAspect();
    if (a <= 0.0) a = (double)dw / (double)dh;
    int fw = ((int)(a * 224.0 + 0.5) / 2) * 2;
    if (fw < 256) fw = 256;
    /* Sprite X is 9-bit: live margins l+r must stay <= 256, so cap at 512
     * (anything wider leaves an unreachable, black/garbage sliver). */
    if (fw > 512) fw = 512;
    if (fw > kPpuMaxFrameWidth) fw = kPpuMaxFrameWidth;
    *w = fw;
}
static void PlokComputeViewport(int fw, int fh, int dw, int dh, SnesDisplayViewport *vp)
{
    double disp = PlokMenu_AspectMode() == kPlokAspect_4x3 ? 4.0 / 3.0 : (double)fw / fh;
    double sx = dw / (disp * fh), sy = (double)dh / fh, sc = sx < sy ? sx : sy;
    vp->height = (int)(fh * sc + 0.5);
    vp->width  = (int)(disp * fh * sc + 0.5);
    vp->x = (dw - vp->width) / 2;
    vp->y = (dh - vp->height) / 2;
}
static int PlokWindowBaseWidth(int fw) { (void)fw; return PlokMenu_WindowBaseWidth(); }
static int PlokWindowBaseHeight(void) { return 224; }
static const char kDefaultIni[] =
    "[General]\n"
    "# Automatically save state on quit and reload on start\n"
    "Autosave = 0\n"
    "\n"
    "# Disable the SDL_Delay that happens each frame (slightly better\n"
    "# perf if your display is set to exactly 60hz)\n"
    "DisableFrameDelay = 0\n"
    "\n"
    "[Graphics]\n"
    "# Render real extra picture on the sides to fit the window (no stretching)\n"
    "Widescreen = 1\n"
    "\n"
    "# Window size (Auto or WidthxHeight)\n"
    "WindowSize = Auto\n"
    "\n"
    "# Fullscreen mode (0=windowed, 1=desktop fullscreen, 2=fullscreen w/mode change)\n"
    "Fullscreen = 0\n"
    "\n"
    "# Window scale (1=100%, 2=200%, 3=300%, etc.)\n"
    "WindowScale = 3\n"
    "\n"
    "# Use the optimized SNES PPU implementation\n"
    "NewRenderer = 1\n"
    "\n"
    "# Don't keep the aspect ratio\n"
    "IgnoreAspectRatio = 0\n"
    "\n"
    "# Remove the sprite limits per scan line\n"
    "NoSpriteLimits = 1\n"
    "\n"
    "[Sound]\n"
    "EnableAudio = 1\n"
    "# 0..100; VolumeUp / VolumeDown move it in 5% steps and show a bar.\n"
    "Volume = 100\n"
    "AudioFreq = 32000\n"
    "AudioChannels = 2\n"
    "AudioSamples = 512\n"
    "\n"
    "[KeyMap]\n"
    "# This section is for system-level shortcuts (save/load state,\n"
    "# fullscreen, pause, etc.). The 12 SNES controller buttons live\n"
    "# in keybinds.ini next to the executable.\n"
    "Fullscreen = Alt+Return\n"
    "Reset = Ctrl+r\n"
    "Pause = Shift+p\n"
    "PauseDimmed = p\n"
    "Turbo = Tab\n"
    "WindowBigger = Ctrl+Up\n"
    "WindowSmaller = Ctrl+Down\n"
    "VolumeUp = Keypad +\n"
    "VolumeDown = Keypad -\n"
    "DisplayPerf = f\n"
    "ToggleRenderer = r\n"
    "SaveStateMenu = F11\n"
    "Rewind = F12\n"
    "Load =      F1,     F2,     F3,     F4,     F5,     F6,     F7,     F8,     F9,     F10\n"
    "Save = Shift+F1,Shift+F2,Shift+F3,Shift+F4,Shift+F5,Shift+F6,Shift+F7,Shift+F8,Shift+F9,Shift+F10\n"
    "\n"
    "[GamepadMap]\n"
    "# Enable each player's gamepad slot. SDL_GameController-compatible\n"
    "# controllers (Xbox, PlayStation, Switch Pro, etc.) auto-detect\n"
    "# when plugged in. Set to false to force keyboard-only.\n"
    "EnableGamepad1 = true\n"
    "EnableGamepad2 = true\n"
    "\n"
    "# Default Xbox-layout mapping. Order matches kKeys_Controls:\n"
    "#   Up, Down, Left, Right, Select, Start, A, B, X, Y, L, R\n"
    "# Edit + restart to rebind. Shoulder = L1/Lb (top), trigger = L2.\n"
    "Controls =   DpadUp, DpadDown, DpadLeft, DpadRight, Back, Start, B, A, Y, X, Lb, Rb\n"
    "ControlsP2 = DpadUp, DpadDown, DpadLeft, DpadRight, Back, Start, B, A, Y, X, Lb, Rb\n";

static void PlokConfigureLauncher(RecompLauncherCGameInfo *gi)
{
    gi->window_icon_path = "assets/img/icon.png";
}
static const SnesDesktopHostGame kGameHost = {
    .display_name        = "Plok",
    .window_title        = "Plok",
    .region              = SNESRECOMP_ROM_REGION,
    .rom_file            = SNESRECOMP_ROM_FILE,
    .expected_sha256_hex = SNESRECOMP_ROM_EXPECTED_SHA256,
    .expected_crc32_hex  = SNESRECOMP_ROM_EXPECTED_CRC32,
    .game_id             = SNESRECOMP_ROM_GAME_ID,
    .build_version       = SNES_GAME_VERSION,
    .game_info           = &kGameInfo,
    .num_players         = 1,
    .begin_sim_frame     = PlokBeginFrame,
    .widescreen_supported = 1, .native_widescreen = 1,
    .prepare_frame = PlokPrepareFrame,
    .shader_supported = 1,
    .window_base_width = PlokWindowBaseWidth,
    .window_base_height = PlokWindowBaseHeight,
    .compute_viewport = PlokComputeViewport,
    .default_config_ini = kDefaultIni,
    .configure_launcher = PlokConfigureLauncher,
    .menu_hotkey = SDLK_INSERT,
    .menu_open = PlokMenu_Open,
    .menu_is_open = PlokMenu_IsOpen,
    .menu_event = PlokMenu_Event,
    .menu_panel = PlokMenu_Panel,
    /* Battery-backed SRAM shows the launcher's SAVES panel. Leave NULL for a
     * title without one. The path is exe-relative. */
    .sram_path           = "saves/save.srm",
};

#ifndef __ANDROID__
#undef main   /* desktop: keep plain main() even if SDL_main.h remapped it */
#endif
int main(int argc, char **argv)
{
    return snesrecomp_desktop_main(&kGameHost, argc, argv);
}
