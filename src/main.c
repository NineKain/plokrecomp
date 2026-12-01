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
/* The level map lives in WRAM at $7E:5400 as a linear array of 16x16 BG
 * entries. Its row stride (level width in tiles, $8A in the levels checked) and
 * the ring->map offsets differ per level and over time, so they are
 * calibrated against what the BG1 ring actually shows (see PlokMapLock). */
/* w: row stride; dc/dr: map col/row of ring (0,0) relative to $6E / $70 (constant
 * within a level while the camera scrolls); base: word index of world tile (col 0,row 0)
 * relative to $7E:5400, updated every frame from $70. */
typedef struct { int w, dc, dr, base; } PlokMap;
static PlokMap g_map = { 256, 0, -18, 0 };
/* Fixed boss/arena rooms have no WRAM map: extend only the floor (rows whose
 * leftmost and rightmost visible tiles are both solid) by repeating the edge
 * tile sideways; everything else in the margin stays sky. */
static int g_arena;
static WsShadowSource PlokArenaProvider(void *ctx, uint32_t tx, uint32_t ty, uint16_t *entry)
{
    (void)ctx;
    int row = ((int)ty - 64) & 31;
    int cl = (g_ppu->hScroll[0] >> 4) & 31, cr = (cl + 15) & 31;
    int left = (int)(tx) < (g_ppu->hScroll[0] >> 4) + 64;
    uint16_t a = g_ppu->vram[(0x5400 + row * 32 + cl) & 0x7FFF], b = g_ppu->vram[(0x5400 + row * 32 + cr) & 0x7FFF];
    /* floor = the unbroken run of solid rows at the bottom of the visible area */
    int rt = (g_ppu->vScroll[0] >> 4) & 31, d = (row - rt) & 31, solid = (a && b) && d <= 14;
    for (int k = 14; solid && k > d; k--) {
        int rr = (rt + k) & 31;
        if (!g_ppu->vram[(0x5400 + rr * 32 + cl) & 0x7FFF] || !g_ppu->vram[(0x5400 + rr * 32 + cr) & 0x7FFF]) solid = 0;
    }
    *entry = solid ? (left ? a : b) : 0;
    return kWsShadowExact;
}
static WsShadowSource PlokBg1Provider(void *ctx, uint32_t tx, uint32_t ty, uint16_t *entry)
{
    (void)ctx;
    /* world Y is published +1024 px (64 rows) so rows above the map stay positive */
    if (ty >= 64 + 2048 || tx >= (uint32_t)g_map.w) return kWsShadowMiss;
    int64_t a = 0x5400 + (((int64_t)ty - 64) * g_map.w + (int64_t)tx + g_map.base) * 2;
    if (a < 0 || a + 1 >= 0x20000) return kWsShadowMiss;
    *entry = (uint16_t)(g_ram[a] | (g_ram[a + 1] << 8));
    return kWsShadowExact;
}
/* Score a candidate mapping against the ring: ok/total over non-empty ring cells. */
static int PlokScore(int w, int c0, int r0, int *ok_out, int *tot_out)
{
    int tot = 0, ok = 0;
    for (int y = 0; y < 32; y++) {
        int mr = y + r0;
        for (int x = 0; x < 32; x++) {
            uint16_t e = g_ppu->vram[(0x5400 + y * 32 + x) & 0x7FFF];
            int mc = x + c0;
            if (!e || mc >= w) continue;
            int a = 0x5400 + (mr * w + mc) * 2;
            if (a < 0 || a + 1 >= 0x20000) continue;
            tot++;
            if (PW(a) == e) ok++;
        }
    }
    *ok_out = ok; *tot_out = tot;
    return tot < 8 ? -1 : ok * 100 / tot;
}
/* Infer the map row stride (in entries) from the ring itself: a run of five
 * non-empty entries in ring row y and the run directly below it in row y+1 must
 * sit exactly one stride apart in the WRAM map. Votes over a few such pairs. */
static int PlokFindStride(void)
{
    static uint8_t votes[1025];
    memset(votes, 0, sizeof votes);
    int pairs = 0;
    for (int y = 0; y < 31 && pairs < 6; y++)
        for (int x = 0; x + 5 <= 32 && pairs < 6; x += 5) {
            uint16_t a[5], b[5];
            int okk = 1;
            for (int i = 0; i < 5; i++) {
                a[i] = g_ppu->vram[(0x5400 + y * 32 + x + i) & 0x7FFF];
                b[i] = g_ppu->vram[(0x5400 + (y + 1) * 32 + x + i) & 0x7FFF];
                if (!a[i] || !b[i]) okk = 0;
            }
            if (!okk) continue;
            pairs++;
            int la[48], na = 0, lb[48], nb = 0;
            for (int w = 0; w < 0x10000 - 5 && (na < 48 || nb < 48); w++) {
                if (na < 48 && PW(w * 2) == a[0] && PW(w * 2 + 2) == a[1] && PW(w * 2 + 4) == a[2] &&
                    PW(w * 2 + 6) == a[3] && PW(w * 2 + 8) == a[4]) la[na++] = w;
                if (nb < 48 && PW(w * 2) == b[0] && PW(w * 2 + 2) == b[1] && PW(w * 2 + 4) == b[2] &&
                    PW(w * 2 + 6) == b[3] && PW(w * 2 + 8) == b[4]) lb[nb++] = w;
            }
            for (int i = 0; i < na; i++)
                for (int j = 0; j < nb; j++) {
                    int d = lb[j] - la[i];
                    if (d >= 32 && d <= 1024 && votes[d] < 250) votes[d]++;
                }
        }
    int best = 0, bv = 1;
    for (int d = 32; d <= 1024; d++) if (votes[d] > bv) { bv = votes[d]; best = d; }
    return best;
}
/* Returns match percent of the locked mapping (-1: not enough ring content yet). */
static int PlokMapLock(void)
{
    if (!g_ppu) return -1;
    int ok, tot, pct = PlokScore(g_map.w, PW(0x6E) + g_map.dc, (int16_t)PW(0x70) + g_map.dr, &ok, &tot);
    static int refine;
    g_map.base = ((int16_t)PW(0x70) + g_map.dr) * g_map.w + g_map.dc;
    if (pct >= 95 || (pct >= 60 && refine++ % 30)) return pct;
    static int sw, scd;
    if (scd-- <= 0) { sw = PlokFindStride(); scd = 10; }
    int ws[4] = { sw, PW(0x8A), 256, 320 }, nw = 0, tried[4];
    int bestscore = -1000000, bw = 0, bc = 0, br = 0, bpct = -1;
    for (int i = 0; i < 4; i++) {
        int w = ws[i], dup = 0;
        if (w < 32 || w > 1024) continue;
        for (int j = 0; j < nw; j++) if (tried[j] == w) dup = 1;
        if (dup) continue;
        tried[nw++] = w;
        for (int c0 = 0; c0 < w; c0++)
            for (int r0 = (int16_t)PW(0x70) - 40; r0 <= (int16_t)PW(0x70) + 2; r0++) {
                int p = PlokScore(w, c0, r0, &ok, &tot);
                if (p < 0) continue;
                int sc = ok - (tot - ok);
                if (sc > bestscore) { bestscore = sc; bw = w; bc = c0 - PW(0x6E); br = r0 - (int16_t)PW(0x70); bpct = p; }
            }
    }
    if (bpct >= 0 && bpct > pct) { g_map.w = bw; g_map.dc = bc; g_map.dr = br; pct = bpct; }
    g_map.base = ((int16_t)PW(0x70) + g_map.dr) * g_map.w + g_map.dc;   /* world col j = ring col + $6E */
    return pct;
}
static int g_wsL, g_wsR;
static int g_inGame;   /* gameplay marker seen this frame: the widened windows apply only then */
/* Actor cull window: the sprite builder ($00:A33x flipped / $00:A3B9 normal)
 * emits an actor only when its screen X is in [-64,255]. Widen to live margins. */
typedef struct { uint32_t pc, on, x9, cull; } PlokCullSite;
static const PlokCullSite kCull[] = {
    {0x00A330, 0x00A33D, 0x00A33A, 0x00A314},
    {0x00A3B9, 0x00A3C6, 0x00A3C3, 0x00A3A6},
};
static void PlokCullHook(CpuState *cpu, uint32_t pc)
{
    if (!g_inGame) return;
    for (unsigned i = 0; i < sizeof kCull / sizeof kCull[0]; i++) {
        if (kCull[i].pc != (pc & 0x7FFFFF)) continue;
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
/* Level-object activation. $02:880D (spawn) and $02:8834 (despawn) test an object against a
 * window around the camera that is only slightly wider than the 4:3 picture, so in widescreen
 * actors popped in/out in view. Same windows, widened by the live margins; the vertical test is
 * unchanged. Hooked after the REP #$30, redirected to the routine's RTS with carry = "outside". */
static void PlokActivateHook(CpuState *cpu, uint32_t pc)
{
    if (!g_inGame) return;   /* world map / story / title screens: leave the original code alone */
    int despawn = ((pc & 0x7FFFFF) == 0x028834);
    int l = g_wsL > 0 ? g_wsL : 0, r = g_wsR > 0 ? g_wsR : 0;
    int x = (int16_t)PW(0x38) - (int16_t)PW(0x6A);     /* object x relative to camera */
    /* original window is cam+0x80 +/- (0xC0 | 0xE0): x in [cam-63, cam+320] / [cam-95, cam+352] */
    int lo = despawn ? -0x5F : -0x3F, hi = despawn ? 0x160 : 0x140;
    int inx = x >= lo - l && x <= hi + r;
    int dy = (int)(uint16_t)(PW(0x6C) + 0x80 - PW(0x3A) + (despawn ? 0xE0 : 0xC0));
    int iny = dy < (despawn ? 0x1C0 : 0x180);
    cpu->_flag_C = !(inx && iny);
    interp_bridge_pre_opcode_redirect(despawn ? 0x028856 : 0x028831);
}
static void PlokBeginFrame(unsigned n)
{
    PlokMenu_ApplyEdges();
    static int hooked;
    if (!hooked) {
        hooked = 1;
        for (unsigned i = 0; i < sizeof kCull / sizeof kCull[0]; i++)
            interp_bridge_add_pre_opcode_hook(kCull[i].pc, PlokCullHook);
        interp_bridge_add_pre_opcode_hook(0x02880F, PlokActivateHook);
        interp_bridge_add_pre_opcode_hook(0x028834, PlokActivateHook);
    }
    (void)n;
    if (g_ppu) {
        int cam = PW(0x6A), lo = PW(0x58), hi = PW(0x5A);
        int gameplay = PW(0x06) == 0x0692 || (PW(0x06) & 0xFEFF) == 0xe0aa;
        g_inGame = gameplay;   /* e0aa/e1aa = pause screen over the live level */
        int normal = gameplay && hi > lo && cam >= lo - 8 && cam <= hi + 8 && hi - lo < 0x2000;
        int arena = gameplay && !normal;   /* camera locked outside its scroll range: a fixed room */
        int play = gameplay;
        /* Terrain margins need the WRAM map to describe the BG1 ring. Verify it
         * (level 1 does; others may not) and fall back to the authentic 4:3
         * picture where it does not, instead of showing garbage. */
        static int st, good, bad;   /* st: 0 unknown, 1 map ok, 2 map unusable */
        /* A death/respawn or fade drops the gameplay marker for a moment; the level (and its map)
         * is unchanged, so keep the lock instead of showing 4:3 again while it re-acquires. */
        static int nplay, lastlvl = -1;
        if (!play) {
            int lv = PW(0x848);
            if (++nplay > 150 || lv != lastlvl) { st = 0; good = bad = 0; }
        } else { nplay = 0; lastlvl = PW(0x848); }
        if (!play) { /* keep st */ }
        else {
            int pct = PlokMapLock();
            if (pct >= 60) { good++; bad = 0; } else if (pct >= 0) { bad++; good = 0; }
            if (st == 1 && bad >= 3) { st = 0; good = 0; }   /* map changed under us: drop to 4:3 until re-matched */
            else if (good >= 8) st = 1; else if (st != 1 && bad >= 20) st = 2;
        }
        /* Fixed rooms (and scrolling levels whose map can't be matched) have no usable WRAM
         * map: use the ring's own content, extending only the floor (PlokArenaProvider). */
        int ringonly = arena || (normal && st == 2);
        if (ringonly) { play = 1; arena = 1; }
        else if (st != 1) play = 0;
        int l = play && normal ? cam - lo : 0, r = play && normal ? hi - cam : 0;
        if (l < 0) l = 0;
        if (r < 0) r = 0;
        if (play && !normal) l = r = 128;
        if (play && !PlokMenu_BlackEdges()) {
            /* Keep Plok at the horizontal centre of the frame. The game's own camera leaves him
             * at native x ~96-122 of 256, so a symmetric split would centre the screen, not him.
             * Total margin is fixed by the frame width (span); bias how it divides. */
            int span = 2 * g_ppu->extraLeftRight;
            int plx = PW(0x426) - (g_ppu->hScroll[0] + 16 * PW(0x6E)) + 31;   /* +31: $426 is ~31px left of his body centre */
            int d = PW(0x06) == 0x0692 ? 128 + span / 2 - plx : span / 2;   /* paused: centre the screen (the PAUSED text is BG3, native-placed) */
            if (d < 0) d = 0;
            if (d > span) d = span;
            int al = l, ar = r;   /* margins the level can supply on each side */
            int nl = d < al ? d : al;
            int nr = span - nl;
            if (nr > ar) { nr = ar; nl = span - nr; if (nl > al) nl = al; }
            /* 256 on one side makes the BG mirror read column -1 (stale pixel -> 1px red line). */
            if (nl > 255) nl = 255;
            if (nr > 255) nr = 255;
            l = nl; r = nr;
        }
        if (PlokMenu_BlackEdges()) l = r = 0;   /* BLACK: plain 4:3 picture */
        int hud = play && PlokMenu_HudCorners() && !PlokMenu_BlackEdges();
        PpuSetWidescreenViewAnchor(g_ppu, true);
        PpuSetExtraSideSpace(g_ppu, l, r, 0);
        if (play) {
            int h0 = g_ppu->hScroll[0], v0 = g_ppu->vScroll[0];
            int x0 = h0 + 16 * PW(0x6E);   /* ring col c holds world col c + $6E */
            int y0 = v0 + 1024;
            if (y0 < 0) y0 = 0;
            if (arena) {
                WsShadowSetWorld(0, (uint32_t)(h0 + 1024), (uint32_t)y0);
                WsShadowSetScroll(0, (uint32_t)h0, (uint32_t)v0);
                WsShadowSetWorldProvider(0, PlokArenaProvider, NULL, false);
                WsShadowSetBlankTile(0, 0);
                WsShadowFrame(g_ppu);
            } else {
            WsShadowSetWorld(0, (uint32_t)x0, (uint32_t)y0);
            WsShadowSetScroll(0, (uint32_t)h0, (uint32_t)v0);
            WsShadowSetWorldProvider(0, PlokBg1Provider, NULL, false);
            WsShadowSetBlankTile(0, 0);
            WsShadowFrame(g_ppu);
            }
            PpuSetWidescreenLayerMirror(g_ppu, 0x02);
            PpuSetWidescreenLayerClamp(g_ppu, 0x04);
            /* HUD (BG3): score + health bar pin to the left corner, lives to the right;
             * only those two row bands move, so centred text (stage cards) is untouched. */
            PpuSetWidescreenHudSplit(g_ppu, hud ? 46 : 0, 120, 170);
            PpuSetWidescreenHudBottomBand(g_ppu, hud ? (PW(0x06) == 0x0692 ? 196 : 201) : 0, hud ? 218 : 0);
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
