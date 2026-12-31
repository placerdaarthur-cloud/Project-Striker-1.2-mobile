// PROJECT STRIKER 1.2 - FPS tatico original (C++17 + raylib). Windows e Linux.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <random>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>
#include <utility>
#include <vector>
#ifdef _WIN32
  // Evita conflito de nomes entre windows.h e raylib (Rectangle, DrawText, ShowCursor...)
  #define WIN32_LEAN_AND_MEAN
  #define NOGDI
  #define NOUSER
  #include <winsock2.h>
  #include <ws2tcpip.h>
  typedef int socklen_t;
#else
  #include <arpa/inet.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <fcntl.h>
  #include <unistd.h>
  #include <dirent.h>
  #include <net/if.h>
  #include <sys/ioctl.h>
  #include <linux/ethtool.h>
  #include <linux/sockios.h>
  typedef int SOCKET;
  const int INVALID_SOCKET = -1;
  #define closesocket close
#endif
#include "raylib.h"
#ifdef PLATFORM_ANDROID
  #include <android_native_app_glue.h>
  #include <unistd.h>
  extern "C" struct android_app* GetAndroidApp(void);
#endif
#include "rlgl.h"

// ===================== CACHE DE GEOMETRIA (desempenho) =====================
// Mapa e armas sao montados uma vez, guardados na placa de video e redesenhados prontos.
// Enquanto "gfx.rec" esta ligado, as chamadas rl* abaixo gravam os triangulos em vez de desenhar.
struct GfxSeg { unsigned int tex; bool noDepth; std::vector<float> pos, uv; std::vector<unsigned char> col; };
struct GeoPart { Mesh mesh; unsigned int tex; bool noDepth; };
struct GeoCache { std::vector<GeoPart> parts; long tris = 0; double used = 0; bool built = false; };
struct Mat34 { float m[12] = {1,0,0,0, 0,1,0,0, 0,0,1,0}; };
static struct Gfx {
    bool rec = false, noDepth = false;
    int mode = RL_QUADS, n = 0;
    unsigned int tex = 0;
    float u = 0, v = 0;
    unsigned char c[4] = {255,255,255,255};
    float p[4][3], t[4][2]; unsigned char pc[4][4];
    Mat34 cur; std::vector<Mat34> stack;
    std::vector<GfxSeg> segs;
} gfx;
static Mat34 gfxMul(const Mat34& a, const Mat34& b) {
    Mat34 r;
    for (int i = 0; i < 3; i++) for (int j = 0; j < 4; j++)
        r.m[i*4+j] = a.m[i*4]*b.m[j] + a.m[i*4+1]*b.m[4+j] + a.m[i*4+2]*b.m[8+j] + (j == 3 ? a.m[i*4+3] : 0.f);
    return r;
}
static void gfxPush() { if (gfx.rec) gfx.stack.push_back(gfx.cur); else rlPushMatrix(); }
static void gfxPop() { if (!gfx.rec) { rlPopMatrix(); return; } if (!gfx.stack.empty()) { gfx.cur = gfx.stack.back(); gfx.stack.pop_back(); } }
static void gfxTranslate(float x, float y, float z) {
    if (!gfx.rec) { rlTranslatef(x, y, z); return; }
    Mat34 t; t.m[3] = x; t.m[7] = y; t.m[11] = z; gfx.cur = gfxMul(gfx.cur, t);
}
static void gfxScale(float x, float y, float z) {
    if (!gfx.rec) { rlScalef(x, y, z); return; }
    Mat34 t; t.m[0] = x; t.m[5] = y; t.m[10] = z; gfx.cur = gfxMul(gfx.cur, t);
}
static void gfxRotate(float deg, float x, float y, float z) {
    if (!gfx.rec) { rlRotatef(deg, x, y, z); return; }
    const float l = std::sqrt(x*x + y*y + z*z); if (l <= 0) return; x /= l; y /= l; z /= l;
    const float a = deg * 0.01745329f, c = std::cos(a), s = std::sin(a), k = 1 - c;
    Mat34 r;
    r.m[0] = x*x*k + c;   r.m[1] = x*y*k - z*s; r.m[2] = x*z*k + y*s;
    r.m[4] = y*x*k + z*s; r.m[5] = y*y*k + c;   r.m[6] = y*z*k - x*s;
    r.m[8] = z*x*k - y*s; r.m[9] = z*y*k + x*s; r.m[10] = z*z*k + c;
    gfx.cur = gfxMul(gfx.cur, r);
}
static void gfxBegin(int mode) { if (!gfx.rec) { rlBegin(mode); return; } gfx.mode = mode; gfx.n = 0; }
static void gfxEnd() { if (!gfx.rec) rlEnd(); }
static unsigned char gfxByte(float v) { return (unsigned char)(v <= 0 ? 0 : v >= 1 ? 255 : v * 255 + .5f); }
static void gfxColor4f(float r, float g, float b, float a) {
    if (!gfx.rec) { rlColor4f(r, g, b, a); return; }
    gfx.c[0] = gfxByte(r); gfx.c[1] = gfxByte(g); gfx.c[2] = gfxByte(b); gfx.c[3] = gfxByte(a);
}
static void gfxColor4ub(unsigned char r, unsigned char g, unsigned char b, unsigned char a) {
    if (!gfx.rec) { rlColor4ub(r, g, b, a); return; }
    gfx.c[0] = r; gfx.c[1] = g; gfx.c[2] = b; gfx.c[3] = a;
}
static void gfxTexCoord(float u, float v) { if (!gfx.rec) rlTexCoord2f(u, v); else { gfx.u = u; gfx.v = v; } }
static void gfxSetTexture(unsigned int id) { if (!gfx.rec) rlSetTexture(id); else gfx.tex = id == rlGetTextureIdDefault() ? 0 : id; }
static void gfxFlush() { if (!gfx.rec) rlDrawRenderBatchActive(); }
static void gfxDepthOff() { if (!gfx.rec) rlDisableDepthMask(); else gfx.noDepth = true; }
static void gfxDepthOn() { if (!gfx.rec) rlEnableDepthMask(); else gfx.noDepth = false; }
static void gfxTri(int a, int b, int c) {
    auto same = [](const float* x, const float* y) { return x[0] == y[0] && x[1] == y[1] && x[2] == y[2]; };
    if (same(gfx.p[a], gfx.p[b]) || same(gfx.p[b], gfx.p[c]) || same(gfx.p[a], gfx.p[c])) return;   // triangulo vazio
    GfxSeg* s = nullptr;
    for (auto& g : gfx.segs) if (g.tex == gfx.tex && g.noDepth == gfx.noDepth) { s = &g; break; }
    if (!s) { gfx.segs.push_back({gfx.tex, gfx.noDepth, {}, {}, {}}); s = &gfx.segs.back(); }
    for (int i : {a, b, c}) {
        s->pos.insert(s->pos.end(), gfx.p[i], gfx.p[i] + 3);
        s->uv.insert(s->uv.end(), gfx.t[i], gfx.t[i] + 2);
        s->col.insert(s->col.end(), gfx.pc[i], gfx.pc[i] + 4);
    }
}
static void gfxVertex(float x, float y, float z) {
    if (!gfx.rec) { rlVertex3f(x, y, z); return; }
    const float* m = gfx.cur.m; float* p = gfx.p[gfx.n];
    p[0] = m[0]*x + m[1]*y + m[2]*z + m[3]; p[1] = m[4]*x + m[5]*y + m[6]*z + m[7]; p[2] = m[8]*x + m[9]*y + m[10]*z + m[11];
    gfx.t[gfx.n][0] = gfx.u; gfx.t[gfx.n][1] = gfx.v; memcpy(gfx.pc[gfx.n], gfx.c, 4);
    if (++gfx.n == (gfx.mode == RL_QUADS ? 4 : 3)) { gfxTri(0, 1, 2); if (gfx.mode == RL_QUADS) gfxTri(0, 2, 3); gfx.n = 0; }
}

static Shader geoShader; static Material geoMat; static bool geoOk = false;
static int locUvOff = -1, locFog = -1, locDay = -1;
static long geoTris = 0;   // triangulos guardados em cache
static void geoInit() {
#ifdef PLATFORM_ANDROID
    const char* vs = "#version 100\nattribute vec3 vertexPosition; attribute vec2 vertexTexCoord; attribute vec4 vertexColor; uniform mat4 mvp;\n"
        "varying vec2 uv; varying vec4 col; varying vec3 pos;\nvoid main(){ uv = vertexTexCoord; col = vertexColor; pos = vertexPosition; gl_Position = mvp*vec4(vertexPosition,1.0); }\n";
    const char* fs = "#version 100\nprecision mediump float; varying vec2 uv; varying vec4 col; varying vec3 pos; uniform sampler2D texture0; uniform vec4 colDiffuse;\n"
        "uniform vec2 uvOff; uniform vec3 fog; uniform vec3 day;\n"
        "void main(){ vec3 c = col.rgb; if (fog.z > 0.0) c = mix(c, vec3(0.55,0.7,0.85), clamp((distance(pos.xz, fog.xy)-20.0)/(fog.z-20.0), 0.0, 1.0));\n"
        "gl_FragColor = texture2D(texture0, uv + uvOff) * vec4(c*day*colDiffuse.rgb, col.a*colDiffuse.a); }\n";
#else
    const char* vs = "#version 330\nin vec3 vertexPosition; in vec2 vertexTexCoord; in vec4 vertexColor; uniform mat4 mvp;\n"
        "out vec2 uv; out vec4 col; out vec3 pos;\nvoid main(){ uv = vertexTexCoord; col = vertexColor; pos = vertexPosition; gl_Position = mvp*vec4(vertexPosition,1.0); }\n";
    const char* fs = "#version 330\nin vec2 uv; in vec4 col; in vec3 pos; uniform sampler2D texture0; uniform vec4 colDiffuse;\n"
        "uniform vec2 uvOff; uniform vec3 fog; uniform vec3 day; out vec4 finalColor;\n"
        "void main(){ vec3 c = col.rgb; if (fog.z > 0.0) c = mix(c, vec3(0.55,0.7,0.85), clamp((distance(pos.xz, fog.xy)-20.0)/(fog.z-20.0), 0.0, 1.0));\n"
        "finalColor = texture(texture0, uv + uvOff) * vec4(c*day*colDiffuse.rgb, col.a*colDiffuse.a); }\n";
#endif
    geoShader = LoadShaderFromMemory(vs, fs);
    geoOk = IsShaderValid(geoShader) && geoShader.id != rlGetShaderIdDefault();
    if (!geoOk) return;   // placa antiga: desenha do jeito de sempre
    geoMat = LoadMaterialDefault(); geoMat.shader = geoShader;
    locUvOff = GetShaderLocation(geoShader, "uvOff"); locFog = GetShaderLocation(geoShader, "fog"); locDay = GetShaderLocation(geoShader, "day");
}
static void geoFree(GeoCache& g) {
    for (auto& p : g.parts) UnloadMesh(p.mesh);
    geoTris -= g.tris; g.parts.clear(); g.tris = 0; g.built = false;
}
static void geoBeginRecord() {
    gfx.rec = true; gfx.noDepth = false; gfx.tex = 0; gfx.u = gfx.v = 0; gfx.cur = Mat34(); gfx.stack.clear(); gfx.segs.clear();
}
static void geoEndRecord(GeoCache& g) {
    gfx.rec = false;
    geoFree(g);
    for (int pass = 0; pass < 2; pass++) for (auto& s : gfx.segs) {   // transparentes por ultimo
        if (s.noDepth != (pass == 1) || s.pos.empty()) continue;
        Mesh m = {};
        m.vertexCount = (int)s.pos.size() / 3; m.triangleCount = m.vertexCount / 3;
        m.vertices = (float*)MemAlloc((unsigned)(s.pos.size() * sizeof(float)));
        m.texcoords = (float*)MemAlloc((unsigned)(s.uv.size() * sizeof(float)));
        m.colors = (unsigned char*)MemAlloc((unsigned)s.col.size());
        memcpy(m.vertices, s.pos.data(), s.pos.size() * sizeof(float));
        memcpy(m.texcoords, s.uv.data(), s.uv.size() * sizeof(float));
        memcpy(m.colors, s.col.data(), s.col.size());
        UploadMesh(&m, false);
        MemFree(m.vertices); MemFree(m.texcoords); MemFree(m.colors);   // ja esta na placa
        m.vertices = nullptr; m.texcoords = nullptr; m.colors = nullptr;
        g.parts.push_back({m, s.tex, s.noDepth}); g.tris += m.triangleCount;
    }
    std::vector<GfxSeg>().swap(gfx.segs);
    geoTris += g.tris; g.built = true;
}
// uvU/uvV rolam a camuflagem; tint pulsa o brilho; fog liga a neblina do mapa
static void geoDraw(const GeoCache& g, float uvU, float uvV, float tint, float fogX, float fogZ, float fogEndD, Vector3 day) {
    if (g.parts.empty()) return;
    rlDrawRenderBatchActive();
    const float off[2] = {uvU, uvV}, none[2] = {0, 0}, fg[3] = {fogX, fogZ, fogEndD}, dy[3] = {day.x, day.y, day.z};
    SetShaderValue(geoShader, locFog, fg, SHADER_UNIFORM_VEC3);
    SetShaderValue(geoShader, locDay, dy, SHADER_UNIFORM_VEC3);
    const unsigned char t = gfxByte(tint);
    const Matrix id = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    for (const auto& p : g.parts) {
        SetShaderValue(geoShader, locUvOff, p.tex ? off : none, SHADER_UNIFORM_VEC2);
        geoMat.maps[MATERIAL_MAP_DIFFUSE].texture.id = p.tex ? p.tex : rlGetTextureIdDefault();
        geoMat.maps[MATERIAL_MAP_DIFFUSE].color = Color{t, t, t, 255};
        if (p.noDepth) rlDisableDepthMask();
        DrawMesh(p.mesh, geoMat, id);
        if (p.noDepth) rlEnableDepthMask();
    }
}
#define rlPushMatrix gfxPush
#define rlPopMatrix gfxPop
#define rlTranslatef gfxTranslate
#define rlRotatef gfxRotate
#define rlScalef gfxScale
#define rlBegin gfxBegin
#define rlEnd gfxEnd
#define rlColor4f gfxColor4f
#define rlColor4ub gfxColor4ub
#define rlTexCoord2f gfxTexCoord
#define rlSetTexture gfxSetTexture
#define rlVertex3f gfxVertex
#define rlDrawRenderBatchActive gfxFlush
#define rlDisableDepthMask gfxDepthOff
#define rlEnableDepthMask gfxDepthOn

// ===================== JANELA E ENTRADA =====================
enum Key { K_ESC = 256, K_SHIFT, K_CTRL, K_LMB, K_RMB, K_BACK, K_TAB, K_COUNT };
static bool keys[K_COUNT], pressed[K_COUNT], running = true;
static int W = 1280, H = 720, mouseX = 0, mouseY = 0, mouseDX = 0, mouseDY = 0;
static std::string typed;
static float wheel = 0;

static bool touchUI = false;   // controles na tela
#ifdef PLATFORM_ANDROID
static bool PHONE = true;      // celular de verdade: teclado do sistema, ID do aparelho
#else
static bool PHONE = false;
#endif
// botao: tecla que ele aperta; ancora x (0 esquerda, 1 meio, 2 direita) e y (0 cima, 1 baixo); r = meia altura; hw > 0 = retangulo
struct TButton { int key; const char* name; int ax, ay; float x, y, r, hw; };
static const TButton TB[] = {
    {0, "ANDAR", 0, 1, 170, -170, 80, 0},        {K_LMB, "FOGO", 2, 1, -125, -215, 68, 0}, {K_RMB, "MIRA", 2, 1, -255, -262, 44, 0},
    {' ', "PULAR", 2, 1, -60, -92, 46, 0},       {'C', "BAIXO", 2, 1, -170, -76, 42, 0},   {'R', "RECARGA", 2, 1, -268, -152, 40, 0},
    {'E', "USAR", 2, 1, -385, -205, 44, 0},      {'V', "FACA", 2, 1, -232, -365, 34, 0},   {'G', "GRANADA", 2, 1, -55, -342, 34, 0},
    {'Q', "FUMACA", 2, 1, -137, -376, 34, 0},    {'F', "LUZ", 2, 1, -55, -424, 33, 0},
    {'1', "ARMA 1", 1, 1, -192, -38, 26, 62},    {'2', "ARMA 2", 1, 1, -60, -38, 26, 62},  {'3', "FACA/MAOS", 1, 1, 72, -38, 26, 62},
    {'4', "PLACA", 1, 1, 184, -40, 34, 0},       {K_ESC, "PAUSA", 1, 0, -215, 36, 27, 0},  {'M', "MAPA", 1, 0, 215, 36, 27, 0},
    {'X', "ADRENALINA", 1, 0, -282, 36, 27, 0},  {'U', "VANT", 1, 0, 282, 36, 27, 0}};
const int NTB = sizeof TB / sizeof *TB;
// ajustes do editor de HUD (guardados em striker_hud.txt)
struct HudAdj { float dx = 0, dy = 0, s = 1; };
static HudAdj hud[NTB]; static int hudAlpha = 6;
static float touchR(int b) { return TB[b].r * hud[b].s; }
static float touchHW(int b) { return TB[b].hw * hud[b].s; }
static void touchPos(int b, float& x, float& y) {
    const TButton& t = TB[b];
    x = (t.ax == 0 ? 0.f : t.ax == 1 ? W / 2.f : (float)W) + t.x + hud[b].dx;
    y = (t.ay == 0 ? 0.f : (float)H) + t.y + hud[b].dy;
    const float r = touchR(b);
    x = std::max(r, std::min(W - r, x)); y = std::max(r, std::min(H - r, y));
}
static bool touchHit(int b, float px, float py) {
    float x, y; touchPos(b, x, y);
    if (TB[b].hw > 0) return std::fabs(px - x) <= touchHW(b) && std::fabs(py - y) <= touchR(b) * 1.15f;
    return std::hypot(px - x, py - y) <= touchR(b) * 1.1f;
}
static void loadHud() {
    for (auto& h : hud) h = HudAdj(); hudAlpha = 6;
    std::ifstream f("striker_hud.txt"); if (!(f >> hudAlpha)) { hudAlpha = 6; return; }
    hudAlpha = std::max(2, std::min(10, hudAlpha));
    int b; HudAdj h; while (f >> b >> h.dx >> h.dy >> h.s) if (b >= 0 && b < NTB) { h.s = std::max(.6f, std::min(1.8f, h.s)); hud[b] = h; }
}
static void saveHud() {
    std::ofstream f("striker_hud.txt"); f << hudAlpha << '\n';
    for (int b = 0; b < NTB; b++) f << b << ' ' << hud[b].dx << ' ' << hud[b].dy << ' ' << hud[b].s << '\n';
}
struct Finger { int id = -1, role = 0; float x = 0, y = 0, sx = 0, sy = 0; };   // role: botao+1, -1 direcional, -2 olhar
static Finger touches[10];
static float stickX = 0, stickY = 0; static bool touchAim = false;
static bool touchVisible(int key);   // so aparece o botao que serve agora
static void touchGame() {
    int n = GetTouchPointCount(); int ids[10]; Vector2 pos[10];
    if (n > 10) n = 10;
    for (int i = 0; i < n; i++) { ids[i] = GetTouchPointId(i); pos[i] = GetTouchPosition(i); }
#ifndef PLATFORM_ANDROID
    n = 0; if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) { n = 1; ids[0] = 0; pos[0] = GetMousePosition(); }   // no PC o mouse faz de dedo
#endif
    bool seen[10] = {}; float lookX = 0, lookY = 0;
    for (int i = 0; i < n; i++) {
        int f = -1;
        for (int k = 0; k < 10; k++) if (touches[k].id == ids[i]) f = k;
        if (f < 0) {
            for (int k = 0; k < 10 && f < 0; k++) if (touches[k].id < 0) f = k;
            if (f < 0) continue;
            Finger& g = touches[f]; g.id = ids[i]; g.x = g.sx = pos[i].x; g.y = g.sy = pos[i].y; g.role = -2;
            for (int b = 1; b < NTB; b++) if (touchVisible(TB[b].key) && touchHit(b, pos[i].x, pos[i].y)) { g.role = b + 1; break; }
            if (g.role == -2) {
                float x, y; touchPos(0, x, y);
                if (std::hypot(pos[i].x - x, pos[i].y - y) <= touchR(0) * 1.7f || (hud[0].dx == 0 && hud[0].dy == 0 && pos[i].x < W * .35f && pos[i].y > H * .45f)) g.role = -1;
            }
            if (g.role > 0) { const int key = TB[g.role - 1].key; if (key == K_RMB) touchAim = !touchAim; pressed[key] = true; }
        }
        seen[f] = true; Finger& g = touches[f];
        if (g.role == -2 || (g.role > 0 && TB[g.role - 1].key == K_LMB)) { lookX += pos[i].x - g.x; lookY += pos[i].y - g.y; }   // da para mirar atirando
        g.x = pos[i].x; g.y = pos[i].y;
    }
    stickX = stickY = 0;
    const float reach = touchR(0);
    for (int k = 0; k < 10; k++) {
        Finger& g = touches[k]; if (g.id < 0) continue;
        if (!seen[k]) { g.id = -1; continue; }
        if (g.role > 0 && TB[g.role - 1].key != K_RMB) keys[TB[g.role - 1].key] = true;
        if (g.role == -1) { stickX = std::max(-1.f, std::min(1.f, (g.x - g.sx) / reach)); stickY = std::max(-1.f, std::min(1.f, (g.y - g.sy) / reach)); }
    }
    if (stickY < -.35f) keys['W'] = true; if (stickY > .35f) keys['S'] = true;
    if (stickX < -.35f) keys['A'] = true; if (stickX > .35f) keys['D'] = true;
    if (stickY < -.95f) keys[K_SHIFT] = true;   // empurrar tudo para frente: correr
    keys[K_RMB] = touchAim;
    mouseDX = (int)(lookX * 2.f); mouseDY = (int)(lookY * 2.f);
}
static void pollInput(bool capture) {
    W = GetScreenWidth(); H = GetScreenHeight();
    for (int k = 32; k < 128; k++) { keys[k] = IsKeyDown(k); pressed[k] = IsKeyPressed(k); }
    auto two = [](int k, int a, int b) { keys[k] = IsKeyDown(a) || IsKeyDown(b); pressed[k] = IsKeyPressed(a) || IsKeyPressed(b); };
    two(K_ESC, KEY_ESCAPE, KEY_ESCAPE); two(K_SHIFT, KEY_LEFT_SHIFT, KEY_RIGHT_SHIFT);
    two(K_CTRL, KEY_LEFT_CONTROL, KEY_RIGHT_CONTROL); two(K_BACK, KEY_BACKSPACE, KEY_BACKSPACE); two(K_TAB, KEY_TAB, KEY_TAB);
    keys[K_LMB] = IsMouseButtonDown(MOUSE_BUTTON_LEFT); pressed[K_LMB] = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    keys[K_RMB] = IsMouseButtonDown(MOUSE_BUTTON_RIGHT); pressed[K_RMB] = IsMouseButtonPressed(MOUSE_BUTTON_RIGHT);
    typed.clear(); wheel = GetMouseWheelMove();
    for (int c = GetCharPressed(); c > 0; c = GetCharPressed()) if (c > 32 && c < 127) typed += (char)c;
    mouseX = GetMouseX(); mouseY = GetMouseY();
    static bool was = false;
    Vector2 d = GetMouseDelta();
    mouseDX = was && capture ? (int)d.x : 0; mouseDY = was && capture ? (int)d.y : 0;
    if (capture != was) { if (capture && !touchUI) DisableCursor(); else EnableCursor(); }
    was = capture;
    if (IsKeyPressed(KEY_BACK)) pressed[K_ESC] = true;   // botao voltar do Android
    if (touchUI) {
        for (int k = 0; k < K_COUNT; k++) if (k == K_LMB || k == K_RMB) { if (capture) keys[k] = pressed[k] = false; }
        if (capture) { mouseDX = mouseDY = 0; touchGame(); }
        else { for (auto& g : touches) g.id = -1; touchAim = false; }
    }
}

// ===================== SOM (gerado por codigo) =====================
// um som por classe de arma (1 a 6) + silenciado; copias para as rajadas nao cortarem o eco
static const int NGUNSND = 7, NVOICE = 5;
static Sound sndGun[NGUNSND][NVOICE]; static int gunVoice = 0;
static Sound sndSlide, sndArmorHit, sndKill, sndDry;
static Sound sndShot, sndHit, sndBreak, sndEnemy, sndStep, sndReload, sndBeep, sndBoom, sndHead, sndUi, sndDing, sndJingle, sndHeart, sndKnife, sndVelcro, sndPlate;
static bool uiSound = true;
static Sound makeSound(float seconds, float freq, float noise, float volume) {
    const int rate = 22050; int n = (int)(rate * seconds);
    std::vector<short> data(n);
    for (int i = 0; i < n; i++) {
        float env = 1 - i / (float)n; env *= env;
        float v = std::sin(6.2831853f * freq * i / rate) * (1 - noise) + (rand() / (float)RAND_MAX * 2 - 1) * noise;
        data[i] = (short)(v * env * volume * 32000);
    }
    Wave w = {(unsigned)n, (unsigned)rate, 16, 1, data.data()};
    return LoadSoundFromWave(w);   // copia os dados
}

// Tiro em camadas: estalo seco + grave que cai + cauda de eco
static Sound makeGunSound(float seconds, float thump, float crack, float tail, float volume) {
    const int rate = 22050; const int n = (int)(rate * seconds);
    std::vector<short> data(n);
    float low = 0, phase = 0;
    for (int i = 0; i < n; i++) {
        const float t = i / (float)rate, noise = rand() / (float)RAND_MAX * 2 - 1;
        low += (noise - low) * .16f;
        phase += 6.2831853f * (thump * (.45f + .55f * std::exp(-t * 28))) / rate;
        float v = noise * crack * std::exp(-t * 85) + std::sin(phase) * .8f * std::exp(-t * 20) + low * (1.5f * std::exp(-t * 26) + tail * std::exp(-t * 7));
        v *= std::min(1.f, (n - i) / (rate * .03f));   // sem estalo no fim
        data[i] = (short)(std::max(-1.f, std::min(1.f, v * volume)) * 32000);
    }
    Wave w = {(unsigned)n, (unsigned)rate, 16, 1, data.data()};
    return LoadSoundFromWave(w);
}
// Vento / arrasto (deslizar): ruido grave que entra e sai suave
static Sound makeWhoosh(float seconds, float smooth, float volume) {
    const int rate = 22050; const int n = (int)(rate * seconds);
    std::vector<short> data(n);
    float low = 0;
    for (int i = 0; i < n; i++) {
        const float k = i / (float)n;
        low += (rand() / (float)RAND_MAX * 2 - 1 - low) * smooth;
        const float env = std::min(1.f, k * 12) * (1 - k) * (1 - k * .4f);
        data[i] = (short)(std::max(-1.f, std::min(1.f, low * env * volume * 3)) * 32000);
    }
    Wave w = {(unsigned)n, (unsigned)rate, 16, 1, data.data()};
    return LoadSoundFromWave(w);
}

// Limpa a tela com cor de 0 a 1
static void clearScreen(float r, float g, float b) {
    rlDrawRenderBatchActive();
    rlClearColor((unsigned char)(r * 255), (unsigned char)(g * 255), (unsigned char)(b * 255), 255);
    rlClearScreenBuffers();
}

// ===================== TEXTO E DESENHO 2D =====================
static void glyph(char ch, unsigned char out[5]) {
    static const unsigned char digits[10][5] = {
        {62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},{24,20,18,127,16},
        {39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},{54,73,73,73,54},{6,73,73,41,30}};
    static const unsigned char let[26][5] = {
        {126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},{127,73,73,73,65},{127,9,9,9,1},
        {62,65,73,73,122},{127,8,8,8,127},{0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},
        {127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},{62,65,81,33,94},{127,9,25,41,70},
        {70,73,73,73,49},{1,1,127,1,1},{63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},
        {7,8,112,8,7},{97,81,73,69,67}};
    static const char* punct = "-:/+.!%<>_$?()";
    static const unsigned char pg[14][5] = {{8,8,8,8,8},{0,54,54,0,0},{32,16,8,4,2},{8,8,62,8,8},{0,96,96,0,0},
        {0,0,95,0,0},{35,19,8,100,98},{8,20,34,65,0},{0,65,34,20,8},{64,64,64,64,64},{36,42,127,42,18},{2,1,81,9,6},{0,28,34,65,0},{0,65,34,28,0}};
    const unsigned char* g = nullptr;
    if (ch >= 'a' && ch <= 'z') ch -= 32;
    if (ch >= '0' && ch <= '9') g = digits[ch - '0'];
    else if (ch >= 'A' && ch <= 'Z') g = let[ch - 'A'];
    else if (ch) { const char* p = strchr(punct, ch); if (p) g = pg[p - punct]; }
    for (int i = 0; i < 5; i++) out[i] = g ? g[i] : 0;
}
static void quad(float x, float y, float w, float h) {
    rlBegin(RL_QUADS); rlVertex2f(x, y); rlVertex2f(x, y + h); rlVertex2f(x + w, y + h); rlVertex2f(x + w, y); rlEnd();
}
static void color(float r, float g, float b, float a = 1) { rlColor4f(r, g, b, a); }
static float textW(const std::string& s, float px) { return s.size() * 6 * px; }
static void text(float x, float y, const std::string& s, float px) {
    for (char ch : s) {
        unsigned char g[5]; glyph(ch, g);
        for (int c = 0; c < 5; c++) for (int r = 0; r < 7; r++) if (g[c] >> r & 1) quad(x + c * px, y + r * px, px, px);
        x += 6 * px;
    }
}
static void textC(float cx, float y, const std::string& s, float px) { text(cx - textW(s, px) / 2, y, s, px); }
static bool button(float x, float y, float w, float h, const std::string& label, bool selected = false) {
    bool hover = mouseX >= x && mouseX <= x + w && mouseY >= y && mouseY <= y + h;
    // Botao em camadas: sombra, superficie, borda superior e acento de selecao.
    color(0, 0, 0, .32f); quad(x + 2, y + 4, w, h);
    if (selected) color(.30f, .17f, .075f, .98f);
    else if (hover) color(.19f, .23f, .29f, .98f);
    else color(.085f, .105f, .14f, .94f);
    quad(x, y, w, h);
    color(1, 1, 1, selected ? .18f : hover ? .13f : .055f); quad(x + 1, y + 1, w - 2, 2);
    color(selected ? 1.f : hover ? .95f : .38f,
          selected ? .55f : hover ? .66f : .46f,
          selected ? .16f : hover ? .28f : .58f, .95f);
    quad(x, y, 4, h);
    color(1, 1, 1, hover || selected ? 1.f : .88f);
    float px = std::min(2.5f, (w - 18) / std::max(1.f, textW(label, 1)));
    textC(x + w / 2 + 2, y + h / 2 - 3.5f * px, label, px);
    if (hover && pressed[K_LMB] && uiSound) PlaySound(sndUi);
    return hover && pressed[K_LMB];
}

// ===================== IDIOMAS E PAISES =====================
enum Txt { T_PLAY, T_ARSENAL, T_SETTINGS, T_QUIT, T_TRAIN, T_RANKED, T_ROOM, T_ARMS, T_CREATE, T_JOIN, T_BACK,
           T_ROUNDS, T_PLAYERS, T_MAP, T_COUNTRY, T_GRAPHICS, T_SENS, T_FOV, T_BROKE, T_RESUME, T_MENU, T_WIN, T_LOSE, T_LEVEL, T_COUNT };
static const char* TR[3][T_COUNT] = {
    {"JOGAR","ARSENAL","CONFIGURACOES","SAIR","TREINO","CS CLASSIFICATORIA","MULTIPLAYER","UPAR ARMAS 6X6","CRIAR","ENTRAR","VOLTAR",
     "ROUNDS","MAX JOGADORES","MAPA","PAIS","GRAFICOS","SENSIBILIDADE","CAMPO DE VISAO","COLETE QUEBRADO!","CONTINUAR","VOLTAR AO MENU","VITORIA","DERROTA","NIVEL"},
    {"JUGAR","ARSENAL","AJUSTES","SALIR","ENTRENAMIENTO","CS CLASIFICATORIA","MULTIJUGADOR","SUBIR ARMAS 6X6","CREAR","ENTRAR","VOLVER",
     "RONDAS","MAX JUGADORES","MAPA","PAIS","GRAFICOS","SENSIBILIDAD","CAMPO DE VISION","CHALECO ROTO!","CONTINUAR","VOLVER AL MENU","VICTORIA","DERROTA","NIVEL"},
    {"PLAY","ARSENAL","SETTINGS","QUIT","TRAINING","CS RANKED","MULTIPLAYER","WEAPON XP 6V6","CREATE","JOIN","BACK",
     "ROUNDS","MAX PLAYERS","MAP","COUNTRY","GRAPHICS","SENSITIVITY","FIELD OF VIEW","ARMOR BROKEN!","RESUME","BACK TO MENU","VICTORY","DEFEAT","LEVEL"}};
struct Country { const char* name; int lang; };
static const Country COUNTRIES[] = {{"BRASIL",0},{"PORTUGAL",0},{"ANGOLA",0},{"ESPANHA",1},{"ARGENTINA",1},{"MEXICO",1},
    {"COLOMBIA",1},{"CHILE",1},{"ESTADOS UNIDOS",2},{"REINO UNIDO",2},{"CANADA",2},{"AUSTRALIA",2}};
const int NCOUNTRY = sizeof COUNTRIES / sizeof *COUNTRIES;

// ===================== ARMAS, PROGRESSO E OPCOES =====================
struct Weapon { const char* name; float dmg, delay; int mag; float spread, recoil, reload, range; int pellets; };
static const Weapon WEAPONS[] = {
    {"FALCAO AR",28,.10f,30,.012f,.012f,2.0f,80,1}, {"VESPA SMG",21,.07f,35,.025f,.008f,1.6f,40,1},
    {"TROVAO 12",14,.80f,7,.070f,.050f,2.6f,25,8}, {"MIRANTE SNP",120,1.30f,5,.001f,.070f,2.8f,150,1},
    {"TOURO LMG",26,.09f,75,.022f,.011f,4.0f,80,1}, {"GRILO PISTOL",30,.22f,15,.015f,.020f,1.3f,40,1},
    {"MP5",22,.075f,30,.016f,.007f,1.7f,45,1}, {"MP40",27,.11f,32,.020f,.009f,2.0f,45,1},
    {"UMP",31,.105f,25,.018f,.011f,1.8f,45,1}, {"M4A1",27,.092f,30,.011f,.009f,2.1f,95,1},
    {"KASTOV 762",34,.125f,30,.017f,.016f,2.4f,110,1}, {"RAM-7",25,.078f,35,.015f,.012f,2.0f,82,1},
    {"LINCE BP",27,.085f,30,.013f,.011f,2.2f,90,1}, {"AGUIA DMR",55,.28f,15,.003f,.030f,2.4f,130,1},
    {"ENXAME P50",20,.065f,50,.020f,.007f,2.5f,45,1}, {"COLOSSO MG",31,.10f,100,.024f,.012f,4.8f,95,1},
    {"CICLONE 12",11,.32f,8,.080f,.035f,2.8f,22,8}, {"GAVIAO SR",75,.55f,10,.002f,.045f,2.6f,130,1},
    {"BISAO BR",36,.12f,20,.016f,.015f,2.3f,100,1}, {"PICADA 9",19,.055f,32,.030f,.008f,1.5f,35,1},
    {"MARRETA .50",70,.50f,6,.008f,.060f,2.4f,60,1}, {"TITA .50",130,1.70f,5,.001f,.090f,3.6f,170,1},
    {"VETOR 45",23,.055f,25,.018f,.007f,1.6f,40,1}, {"AK-47",36,.10f,30,.016f,.018f,2.4f,100,1},
    {"SCAR-H",40,.115f,20,.012f,.015f,2.5f,110,1}, {"AA-12",9,.20f,20,.085f,.018f,3.4f,22,8},
    {"TORNADO",17,.045f,200,.030f,.005f,5.5f,80,1}};
const int NW = sizeof WEAPONS / sizeof *WEAPONS;
static const int CAT_OF[NW] = {1,2,3,4,5,6, 2,2,2,1,1,1, 1,4,2,5,3,4, 1,2,6,4, 2,1,1,3,5};
struct Camo { const char* name; int kills; float r, g, b; };
static const Camo CAMOS[] = {{"PADRAO",0,.36f,.38f,.42f},{"MATA",10,.2f,.35f,.18f},{"DESERTO",25,.65f,.52f,.3f},
    {"OCEANO",50,.1f,.35f,.6f},{"BRASA",100,.75f,.22f,.08f},{"OURO",250,.95f,.75f,.15f},
    {"VOID PRISM",0,1,1,1},{"RUBI SOLAR",0,.85f,.12f,.22f},{"NEBULA MITICA",0,.35f,.12f,.85f},
    {"VENENO REAL",0,.05f,.72f,.22f},{"ECLIPSE NEON",0,.30f,.12f,.85f},{"ASCENSAO 100",0,.85f,.85f,.95f}}; // 75, 90 e 100
const int NC = sizeof CAMOS / sizeof *CAMOS;
enum Slot { SL_SIGHT, SL_MUZZLE, SL_STOCK, SL_MAG, SL_GRIP, NSLOT };
static const char* SLOTNAMES[NSLOT] = {"MIRA", "BOCA", "CORONHA", "PENTE", "PUNHO"};
struct Part { const char* name; int level; const char* info; };
static const int NPART[NSLOT] = {13, 6, 6, 4, 4};
static const Part PARTS[NSLOT][13] = {
    {{"PADRAO",1,"MIRA DE FABRICA"},{"PONTO RUBI",5,"PONTO VERMELHO"},{"HOLO",12,"RETICULO HOLOGRAFICO"},{"LUNETA 4X",25,"ZOOM LONGO"},{"PRISMA 3X",32,"ZOOM INTERMEDIARIO"},{"REFLEX MINI",42,"MIRA ABERTA COMPACTA"},
     {"PONTO VERDE",8,"PONTO VERDE"},{"DELTA AMBAR",16,"SETA LARANJA"},{"HOLO CIANO",22,"CIRCULO CIANO"},{"CRUZ ROXA",28,"CRUZ ROXA"},{"TERMICA",36,"CANTOS LARANJA"},{"ACO 6X",48,"LUNETA VERDE"},{"ARCO-IRIS",55,"MUDA DE COR"}},
    {{"PADRAO",1,"SEM EFEITO"},{"SUPRESSOR",8,"SILENCIO +ALCANCE"},{"COMPENSADOR",18,"+CONTROLE -PRECISAO"},{"FREIO",35,"+PRECISAO -MIRA"},{"SILENC. PESADO",14,"+ALCANCE -MIRA"},{"OCULTA CHAMA",28,"SEM CLARAO"}},
    {{"PADRAO",1,"SEM EFEITO"},{"LEVE",10,"+MOVIMENTO -CONTROLE"},{"PESADA",22,"+CONTROLE -MOVIMENTO"},{"DOBRADA",40,"+MOVIMENTO -PRECISAO"},{"TATICA",16,"+PRECISAO +CONTROLE"},{"ESQUELETO",30,"+CORRIDA -CONTROLE"}},
    {{"PADRAO",1,"SEM EFEITO"},{"ESTENDIDO",15,"+40% BALAS"},{"TAMBOR",30,"2X BALAS -MOVIMENTO"},{"RAPIDO",45,"+RECARGA"}},
    {{"NENHUM",1,"SEM EFEITO"},{"VERTICAL",6,"+CONTROLE -MIRA"},{"ANGULAR",20,"+MIRA -CONTROLE"},{"BIPE",38,"FIRME AGACHADO -MIRA"}}};
static const int PRICE[NW] = {2700,1200,1500,4500,4000,0,1500,1400,1300,2900,3100,2850,3000,3400,1900,4700,2200,3800,3100,1100,900,5500, 1600,2700,3200,3500,5000};
const int PISTOL = 5;
static bool hasSlot(int w, int slot) {
    if (w == 26 && (slot == SL_MUZZLE || slot == SL_STOCK || slot == SL_GRIP)) return false;   // minigun
    if (w == 25 && (slot == SL_STOCK || slot == SL_GRIP)) return false;
    if (w == 22 && slot == SL_STOCK) return false;
    if (slot == SL_STOCK) return w != PISTOL && w != 11 && w != 12 && w != 14 && w != 20;   // bullpups e revolver
    if (slot == SL_GRIP) return w != PISTOL && w != 14 && w != 20;
    return true;
}
static bool builtinScope(int w) { return w == 3 || w == 13 || w == 17 || w == 21; }
struct Save {
    int xp[NW] = {}, kills[NW] = {}, camo[NW] = {};
    int weapon = 0, country = 0, quality = 2, rounds = 6, maxPlayers = 8, map = 0, rank = 0;
    float sens = 1.0f, fov = 80;
    int audio = 1, roomTeam = 0;
    int att[NW][NSLOT] = {};
    int rubyCoins = 0;
    int ownedCosmetics[6][6] = {}; // categoria x raridade
    int equippedCosmetics[6] = {-1,-1,-1,-1,-1,-1};
    int premiumCamoOwned[2] = {};
} sv;
// ===================== ROUPAS, COFRE E RUBY COIN =====================
enum CosmeticCategory { CAT_HAIR, CAT_HAT, CAT_MASK, CAT_SHIRT, CAT_PANTS, CAT_SHOES };
static const char* COS_CATEGORY[6] = {"CABELO", "CHAPEU", "MASCARA", "CAMISA", "CALCA", "SAPATO"};
static const char* COS_RARITY[6] = {"COMUM", "INCOMUM", "RARO", "EPICO", "LENDARIO", "MITICO"};
static const int COS_PRICE[6] = {300, 750, 1500, 3200, 5500, 8500};
static Color cosmeticGlow(int rarity) {
    static const Color colors[6] = {{235,235,240,255},{65,210,115,255},{55,145,255,255},{175,75,245,255},{255,165,45,255},{245,65,185,255}};
    return colors[std::max(0,std::min(5,rarity))];
}
static const char* COS_NAMES[6][6] = {
    {"CORTE CLASSICO","CORTE URBANO","CORTE FADE","CORTE NEON","CABELEIRA FENIX","CABELEIRA ASTRAL"},
    {"BONE LISO","BONE STREET","GORRO TATICO","CAPACETE URBANO","COROA SOLAR","CAPACETE CELESTIAL"},
    {"MASCARA SIMPLES","MASCARA CAMUFLADA","MASCARA REFORCADA","MASCARA FANTASMA","MASCARA DRAGAO","MASCARA COSMICA"},
    {"CAMISA BASICA","CAMISA STREET","CAMISA COMBAT","JAQUETA SHADOW","JAQUETA PHOENIX","JAQUETA NEBULA"},
    {"CALCA CARGO","CALCA URBANA","CALCA TATICA","CALCA PREDADOR","CALCA INFERNO","CALCA GALAXIA"},
    {"TENIS BASICO","BOTA STREET","BOTA TATICA","BOTA SHADOW","BOTA MAGMA","BOTA ASTRAL"}
};
static Color cosmeticColor(int category, int rarity) {
    static const Color palette[6][6] = {
        {{95,65,45,255},{45,35,30,255},{30,45,65,255},{45,25,80,255},{210,90,35,255},{80,220,245,255}},
        {{80,80,85,255},{35,85,55,255},{35,55,90,255},{65,35,105,255},{220,145,35,255},{100,65,220,255}},
        {{75,75,78,255},{45,65,55,255},{35,55,85,255},{45,35,75,255},{165,55,35,255},{65,35,145,255}},
        {{75,85,75,255},{45,70,55,255},{40,60,95,255},{55,40,95,255},{170,65,30,255},{40,100,155,255}},
        {{65,70,60,255},{45,60,45,255},{45,55,85,255},{55,40,85,255},{145,55,25,255},{50,55,145,255}},
        {{65,65,65,255},{50,65,55,255},{40,55,80,255},{55,40,85,255},{175,85,25,255},{65,55,165,255}}
    };
    return palette[std::max(0,std::min(5,category))][std::max(0,std::min(5,rarity))];
}
static int xpNeed(int lv) { return 200 + 20 * (lv - 1); }   // cada nivel pede mais XP
static int levelOf(int xp, int* into = nullptr) {
    int lv = 1;
    while (lv < 100 && xp >= xpNeed(lv)) xp -= xpNeed(lv++);
    if (into) *into = xp;
    return lv;
}
static int level(int w, int* into = nullptr) { return levelOf(sv.xp[w], into); }
static void sfx(const Sound& snd) { if (sv.audio) PlaySound(snd); }
const int CAMO_OURO = 5;
const int CAMO_VOID = 6;   // VOID PRISM: desbloqueia no nivel 30
const int CAMO_RUBY = 7, CAMO_MYTHIC = 8;
const int CAMO_VENENO = 9, CAMO_ECLIPSE = 10, CAMO_ASCENSAO = 11;
static int camoLevel(int c) {
    if (c == CAMO_VOID) return 30;
    if (c == CAMO_OURO) return 70;
    if (c == CAMO_VENENO) return 75;
    if (c == CAMO_ECLIPSE) return 90;
    if (c == CAMO_ASCENSAO) return 100;
    return 0;
}
static bool camoOpen(int w, int c) {
    if (c == CAMO_RUBY) return sv.premiumCamoOwned[0] != 0;
    if (c == CAMO_MYTHIC) return sv.premiumCamoOwned[1] != 0;
    return camoLevel(c) ? level(w) >= camoLevel(c) : sv.kills[w] >= CAMOS[c].kills;
}
static void writeSave();
// ===================== EXTRAS: OPCOES, ESTATISTICAS E DESAFIOS =====================
const int WK_NADE = NW, WK_KNIFE = NW + 1, WF_HEAD = 64;   // codigos de arma no aviso de eliminacao
struct Cfg { int volume = 8, crossColor = 0, crossStyle = 0, crossSize = 5, crossGap = 4, invertY = 0, adsToggle = 0, crouchToggle = 0,
    autoReload = 1, fps = 0, numbers = 1, compass = 1, adsSens = 5, difficulty = 1, timeOfDay = 0, rain = 0, fullscreen = 0, shake = 1, blood = 1, marks = 1; } cfg;
static std::string nick = "VOCE";
static unsigned int profileId = 0;
static std::vector<unsigned int> friendIds;
static std::string friendInput;
static bool editingProfileNick = false;
// ===================== ID DE CADA JOGADOR =====================
const unsigned int ID_RESERVADO = 48432851u;   // so a copia do dono usa este numero
// o ID fica na pasta do usuario do computador: nao muda quando voce compila ou move o jogo
static std::string profilePath() {
#ifdef _WIN32
    const char* dir = std::getenv("APPDATA"); const char* file = "\\striker_profile.txt";
#else
    const char* dir = std::getenv("HOME"); const char* file = "/.striker_profile.txt";
#endif
    return dir ? std::string(dir) + file : std::string("striker_profile.txt");
}
static unsigned int newProfileId() {   // numero de 8 digitos sorteado
    std::random_device rd;
    const unsigned long long now = (unsigned long long)std::chrono::high_resolution_clock::now().time_since_epoch().count();
    std::mt19937_64 gen(now ^ ((unsigned long long)rd() << 32) ^ rd());
    unsigned int id;
    do id = 10000000u + (unsigned int)(gen() % 90000000u); while (id == ID_RESERVADO);
    return id;
}
// ---- ID DO APARELHO: vem do endereco de fabrica da placa de rede, que fica no hardware.
// Formatar, reinstalar ou trocar Windows <-> Linux no mesmo computador nao muda o ID.
static std::string onlyHex(const std::string& t) {
    std::string r; for (char c : t) if (std::isxdigit((unsigned char)c)) r += (char)std::toupper((unsigned char)c);
    return r.size() == 12 && r != "000000000000" && r != "FFFFFFFFFFFF" ? r : std::string();
}
// placas fisicas do computador: (e sem fio?, endereco)
static std::vector<std::pair<int, std::string>> boardAddresses() {
    std::vector<std::pair<int, std::string>> out;
#ifdef _WIN32
    FILE* pipe = _popen("powershell -NoProfile -NonInteractive -Command \"Get-NetAdapter -Physical | ForEach-Object { '{0};{1};{2}' -f $_.PermanentAddress,$_.PnPDeviceID,$_.MediaType }\"", "r");
    if (!pipe) return out;
    char line[600];
    while (std::fgets(line, sizeof line, pipe)) {
        const std::string l = line; const size_t a = l.find(';'), b = a == std::string::npos ? a : l.find(';', a + 1);
        if (b == std::string::npos || l.compare(a + 1, 4, "PCI\\") != 0) continue;   // so placas internas
        const std::string mac = onlyHex(l.substr(0, a));
        if (!mac.empty()) out.push_back({l.find("802.3", b) == std::string::npos ? 1 : 0, mac});
    }
    _pclose(pipe);
#else
    DIR* d = opendir("/sys/class/net"); if (!d) return out;
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    while (dirent* e = readdir(d)) {
        const std::string name = e->d_name, base = "/sys/class/net/" + name;
        if (name[0] == '.') continue;
        char link[512]; const ssize_t n = readlink((base + "/device/subsystem").c_str(), link, sizeof link - 1);
        if (n <= 0) continue;
        link[n] = 0; const char* slash = std::strrchr(link, '/');
        if (!slash || std::strcmp(slash + 1, "pci") != 0) continue;   // so placas internas
        std::string mac;
        if (fd >= 0) {   // endereco gravado na fabrica
            alignas(8) unsigned char raw[sizeof(ethtool_perm_addr) + 32] = {};
            ethtool_perm_addr* q = reinterpret_cast<ethtool_perm_addr*>(raw); q->cmd = ETHTOOL_GPERMADDR; q->size = 32;
            const unsigned char* hw = raw + sizeof(ethtool_perm_addr);
            ifreq r = {}; std::snprintf(r.ifr_name, sizeof r.ifr_name, "%s", name.c_str()); r.ifr_data = (char*)raw;
            if (ioctl(fd, SIOCETHTOOL, &r) == 0 && q->size == 6) { char t[16]; std::snprintf(t, sizeof t, "%02X%02X%02X%02X%02X%02X", hw[0], hw[1], hw[2], hw[3], hw[4], hw[5]); mac = onlyHex(t); }
        }
        if (mac.empty()) {
            std::ifstream type(base + "/addr_assign_type"), addr(base + "/address"); int kind = -1; std::string t;
            if (type >> kind && kind == 0 && addr >> t) mac = onlyHex(t);
        }
        struct stat_wireless { static bool is(const std::string& p) { DIR* w = opendir((p + "/wireless").c_str()); if (w) closedir(w); return w != nullptr; } };
        if (!mac.empty()) out.push_back({stat_wireless::is(base) ? 1 : 0, mac});
    }
    if (fd >= 0) closesocket(fd);
    closedir(d);
#endif
    return out;
}
static unsigned int idFromAddresses(std::vector<std::pair<int, std::string>> list) {
    if (list.empty()) return 0;
    std::sort(list.begin(), list.end());   // cabo antes de Wi-Fi, depois o menor endereco
    unsigned long long h = 1469598103934665603ull;
    for (char c : "STRIKER:" + list[0].second) { h ^= (unsigned char)c; h *= 1099511628211ull; }
    unsigned int id = 10000000u + (unsigned int)(h % 90000000ull);
    return id == ID_RESERVADO ? id + 1 : id;
}
#ifdef PLATFORM_ANDROID
// chama um metodo da MainActivity (Java)
template <class F> static void withActivity(F f) {
    android_app* app = GetAndroidApp();
    JavaVM* vm = app->activity->vm; JNIEnv* env = nullptr; bool attached = false;
    if (vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) { if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return; attached = true; }
    jclass cls = env->GetObjectClass(app->activity->clazz);
    f(env, app->activity->clazz, cls);
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(cls);
    if (attached) vm->DetachCurrentThread();
}
#endif
static std::string deviceCode() {   // codigo que o Android da para cada aparelho: continua igual depois de reinstalar
    std::string code;
#ifdef PLATFORM_ANDROID
    withActivity([&](JNIEnv* env, jobject act, jclass cls) {
        jmethodID id = env->GetMethodID(cls, "deviceCode", "()Ljava/lang/String;"); if (!id) return;
        jstring s = (jstring)env->CallObjectMethod(act, id); if (!s) return;
        const char* c = env->GetStringUTFChars(s, nullptr); if (c) { code = c; env->ReleaseStringUTFChars(s, c); }
        env->DeleteLocalRef(s);
    });
#endif
    return code;
}
static int storageState = 0; static float storageT = 0;
// 0 = sem permissao, 1 = progresso antigo recuperado agora, 2 = copia atualizada
static int syncSave() {
    int r = 0;
#ifdef PLATFORM_ANDROID
    withActivity([&](JNIEnv* env, jobject act, jclass cls) { jmethodID id = env->GetMethodID(cls, "syncSave", "()I"); if (id) r = env->CallIntMethod(act, id); });
#endif
    return r;
}
static void askStorage() {
#ifdef PLATFORM_ANDROID
    withActivity([&](JNIEnv* env, jobject act, jclass cls) { jmethodID id = env->GetMethodID(cls, "askStorage", "()V"); if (id) env->CallVoidMethod(act, id); });
#endif
}
// abre o teclado do celular (Gboard) numa caixinha; a resposta chega em striker_texto.txt
static void askText(int field, const char* title, const std::string& current, int type) {
    (void)field; (void)title; (void)current; (void)type;
#ifdef PLATFORM_ANDROID
    withActivity([&](JNIEnv* env, jobject act, jclass cls) {
        jmethodID id = env->GetMethodID(cls, "askText", "(ILjava/lang/String;Ljava/lang/String;I)V"); if (!id) return;
        jstring t = env->NewStringUTF(title), c = env->NewStringUTF(current.c_str());
        env->CallVoidMethod(act, id, field, t, c, type);
        env->DeleteLocalRef(t); env->DeleteLocalRef(c);
    });
#endif
}
// So o computador do dono usa o ID 48432851: ele tem o arquivo striker_dono.txt (criado pelo SOU_O_DONO.bat).
static bool donoPC = false;
static bool isOwnerPc() {
#ifdef _WIN32
    const char* dir = std::getenv("APPDATA"); const char* file = "\\striker_dono.txt";
#else
    const char* dir = std::getenv("HOME"); const char* file = "/.striker_dono.txt";
#endif
    return dir && std::ifstream(std::string(dir) + file).good();
}
static void saveProfile() { std::ofstream f(profilePath()); f << profileId << '\n'; for (auto id : friendIds) f << id << '\n'; }
static void loadProfile() {
    std::ifstream f(profilePath());
    bool copied = false;
    if (!f) { f.clear(); f.open("striker_profile.txt"); copied = true; }   // perfil antigo na pasta do jogo: pode ter vindo de outra pessoa
    if (!(f >> profileId)) profileId = 0;
    unsigned int id = 0;
    while (f >> id && friendIds.size() < 64) if (id && id != profileId && std::find(friendIds.begin(), friendIds.end(), id) == friendIds.end()) friendIds.push_back(id);
    f.close();
    if (copied) profileId = 0;   // nunca herda o ID de um arquivo copiado junto com o jogo
    donoPC = isOwnerPc();
    if (donoPC) profileId = ID_RESERVADO;
    else {
        const std::string code = PHONE ? deviceCode() : std::string();
        const unsigned int device = !code.empty() ? idFromAddresses({{0, code}}) : idFromAddresses(boardAddresses());
        if (device) profileId = device;                                              // numero sorteado pelo aparelho: permanente e unico
        else if (!profileId || profileId == ID_RESERVADO) profileId = newProfileId();   // sem placa: sorteia e guarda no arquivo
    }
    friendIds.erase(std::remove(friendIds.begin(), friendIds.end(), profileId), friendIds.end());
    saveProfile();   // grava na hora, mesmo que o jogo feche sem aviso
}

static int brSquad = 1;   // battle royale: 1 = amigos no mesmo time
static int optBots = 5, optInfinite = 0, optHeadOnly = 0, optLowGrav = 0;   // so no treino
static int optWeapon2 = 9, optKnives = 0, optKnifeSkin = 0, optTouch = 0;   // 2a arma, facas compradas (bits), cor usada, toque
static int* newFields[] = {&optBots, &optInfinite, &optHeadOnly, &optLowGrav, &brSquad, &optWeapon2, &optKnives, &optKnifeSkin, &optTouch};
struct Stats { int kills = 0, deaths = 0, shots = 0, hits = 0, heads = 0, longest = 0, bestStreak = 0, seconds = 0, wins = 0, losses = 0,
    knife = 0, nade = 0, plants = 0, defuses = 0, multi = 0, achMask = 0, day = 0, daily[3] = {0, 0, 0}, dailyDone = 0; } st;
static int* cfgFields[] = {&cfg.volume,&cfg.crossColor,&cfg.crossStyle,&cfg.crossSize,&cfg.crossGap,&cfg.invertY,&cfg.adsToggle,&cfg.crouchToggle,&cfg.autoReload,&cfg.fps,
    &cfg.numbers,&cfg.compass,&cfg.adsSens,&cfg.difficulty,&cfg.timeOfDay,&cfg.rain,&cfg.fullscreen,&cfg.shake,&cfg.blood,&cfg.marks};
static int* stFields[] = {&st.kills,&st.deaths,&st.shots,&st.hits,&st.heads,&st.longest,&st.bestStreak,&st.seconds,&st.wins,&st.losses,&st.knife,&st.nade,&st.plants,&st.defuses,
    &st.multi,&st.achMask,&st.day,&st.daily[0],&st.daily[1],&st.daily[2],&st.dailyDone};
static void loadExtra() {
    std::ifstream f("striker_extra.txt"); if (!f) return;
    if (!(f >> nick)) return;
    for (int* v : cfgFields) if (!(f >> *v)) return;
    for (int* v : stFields) if (!(f >> *v)) return;
    for (int* v : newFields) if (!(f >> *v)) break;
    optBots = std::max(1, std::min(11, optBots)); optKnives &= 7; optKnifeSkin = std::max(0, std::min(2, optKnifeSkin)); optWeapon2 = std::max(0, std::min(NW - 1, optWeapon2));
    auto cl = [](int& v, int a, int b) { v = std::max(a, std::min(b, v)); };
    cl(cfg.volume, 0, 10); cl(cfg.crossColor, 0, 5); cl(cfg.crossStyle, 0, 3); cl(cfg.crossSize, 2, 12); cl(cfg.crossGap, 0, 12); cl(cfg.adsSens, 2, 10); cl(cfg.difficulty, 0, 3); cl(cfg.timeOfDay, 0, 2);
    if (nick.size() > 12) nick.resize(12);
}
static void writeExtra() {
    std::ofstream f("striker_extra.txt"); f << nick << '\n';
    for (int* v : cfgFields) f << *v << ' ';
    f << '\n'; for (int* v : stFields) f << *v << ' ';
    f << '\n'; for (int* v : newFields) f << *v << ' ';
}
struct Ach { const char* name; const char* info; int* value; int goal, reward; };
static const Ach ACH[] = {
    {"PRIMEIRO SANGUE","1 ELIMINACAO",&st.kills,1,50},{"SOLDADO","50 ELIMINACOES",&st.kills,50,150},{"VETERANO","250 ELIMINACOES",&st.kills,250,400},{"LENDA","1000 ELIMINACOES",&st.kills,1000,1500},
    {"BOA MIRA","10 TIROS NA CABECA",&st.heads,10,100},{"CIRURGIAO","100 TIROS NA CABECA",&st.heads,100,600},{"FRANCO","ELIMINE A 30 METROS",&st.longest,30,200},
    {"EMBALADO","5 SEGUIDAS SEM MORRER",&st.bestStreak,5,200},{"IMPARAVEL","10 SEGUIDAS SEM MORRER",&st.bestStreak,10,500},{"ACOUGUEIRO","10 COM A FACA",&st.knife,10,300},
    {"EXPLOSIVO","10 COM GRANADA",&st.nade,10,300},{"DUPLA","5 MULTIABATES",&st.multi,5,250},{"VENCEDOR","1 PARTIDA VENCIDA",&st.wins,1,100},{"CAMPEAO","20 PARTIDAS VENCIDAS",&st.wins,20,1000},
    {"SABOTADOR","PLANTE 5 BOMBAS",&st.plants,5,250},{"HEROI","DESARME 5 BOMBAS",&st.defuses,5,300},{"GATILHO","5000 TIROS",&st.shots,5000,400},{"MARATONA","2 HORAS DE JOGO",&st.seconds,7200,500}};
const int NACH = sizeof ACH / sizeof *ACH;
struct Daily { const char* name; int goal, reward; };
static const Daily DAILY[6] = {{"ELIMINE 15 INIMIGOS",15,200},{"ACERTE 5 NA CABECA",5,200},{"2 COM A FACA",2,150},{"3 COM GRANADA",3,200},{"VENCA 1 PARTIDA",1,300},{"5 SEM MORRER",5,250}};
static int dailyType(int slot) { return (st.day + slot * 2) % 6; }
static std::string toastText; static float toastT = 0;
static void toast(const std::string& s) { toastText = s; toastT = 3.5f; }
static void checkDay() {
    int today = (int)(time(nullptr) / 86400);
    if (today != st.day) { st.day = today; st.daily[0] = st.daily[1] = st.daily[2] = 0; st.dailyDone = 0; }
}
static void dailyAdd(int type, int amount, bool absolute = false) {
    checkDay();
    for (int s = 0; s < 3; s++) if (dailyType(s) == type && !(st.dailyDone >> s & 1)) {
        st.daily[s] = absolute ? std::max(st.daily[s], amount) : st.daily[s] + amount;
        if (st.daily[s] >= DAILY[type].goal) { st.dailyDone |= 1 << s; sv.rubyCoins += DAILY[type].reward; toast(std::string("DESAFIO COMPLETO +") + std::to_string(DAILY[type].reward)); sfx(sndJingle); writeSave(); }
    }
}
static void checkAch() {
    for (int i = 0; i < NACH; i++) if (!(st.achMask >> i & 1) && *ACH[i].value >= ACH[i].goal) {
        st.achMask |= 1 << i; sv.rubyCoins += ACH[i].reward; toast(std::string("CONQUISTA: ") + ACH[i].name + " +" + std::to_string(ACH[i].reward)); sfx(sndJingle); writeSave(); writeExtra();
    }
}
static const char* L(const char* pt, const char* es, const char* en) { int l = COUNTRIES[sv.country].lang; return l == 0 ? pt : l == 1 ? es : en; }
static const char* tr(Txt t) { return TR[COUNTRIES[sv.country].lang][t]; }
static void loadSave() {
    std::ifstream f("save2.txt");
    bool legacySix = false;
    if (!f) { f.clear(); f.open("save.txt"); legacySix = true; } // progresso da versao antiga
    if (!f) return;

    std::string tag;
    if (!(f >> tag)) return;
    int count = 0, storedWeaponCount = 0;
    if (tag == "STRIKER_SAVE_V2") {
        if (!(f >> count)) return;
        const int storedCount = std::max(0, std::min(64, count));
        storedWeaponCount = storedCount;
        for (int i = 0; i < storedCount; i++) { int xp=0, kills=0, camo=0; if (!(f >> xp >> kills >> camo)) break; if (i < NW) { sv.xp[i]=xp; sv.kills[i]=kills; sv.camo[i]=camo; } }
        count = std::min(storedCount, NW);
    } else {
        // Formato antigo sem cabecalho: save2.txt tinha 9 armas e save.txt tinha 6.
        count = legacySix ? 6 : 9; storedWeaponCount = count;
        sv.xp[0] = std::atoi(tag.c_str());
        f >> sv.kills[0] >> sv.camo[0];
        for (int i = 1; i < count && i < NW; i++) f >> sv.xp[i] >> sv.kills[i] >> sv.camo[i];
    }
    for (int i = count; i < NW; i++) { sv.xp[i] = 0; sv.kills[i] = 0; sv.camo[i] = 0; }
    if (!(f >> sv.weapon >> sv.country >> sv.quality >> sv.rounds >> sv.maxPlayers >> sv.map >> sv.rank >> sv.sens >> sv.fov)) return;
    int audio; if (f >> audio) sv.audio = audio != 0;
    for (int w = 0; w < storedWeaponCount; w++) for (int k = 0; k < NSLOT; k++) {
        int v = 0; if (!(f >> v)) v = 0;
        if (w < NW) sv.att[w][k] = v >= 0 && v < NPART[k] && hasSlot(w, k) ? v : 0;
    }
    // Extensao opcional: saves antigos continuam funcionando.
    if (!(f >> sv.rubyCoins)) sv.rubyCoins = 0;
    sv.rubyCoins = std::max(0, sv.rubyCoins);
    for (int c = 0; c < 6; ++c) for (int r = 0; r < 6; ++r) {
        int v = 0; if (f >> v) sv.ownedCosmetics[c][r] = v ? 1 : 0;
    }
    for (int c = 0; c < 6; ++c) {
        int v = -1; if (f >> v) sv.equippedCosmetics[c] = (v >= 0 && v < 6 && sv.ownedCosmetics[c][v]) ? v : -1;
    }
    for (int i=0;i<2;i++) { int v=0; if(f >> v) sv.premiumCamoOwned[i]=v?1:0; }
    auto cl = [](int& v, int a, int b) { v = std::max(a, std::min(b, v)); };
    cl(sv.weapon, 0, NW - 1);
    for (int w = 0; w < NW; w++) if (sv.camo[w] >= 0 && sv.camo[w] < NC && !camoOpen(w, sv.camo[w])) sv.camo[w] = 0;
    cl(sv.country, 0, NCOUNTRY - 1); cl(sv.quality, 0, 3); cl(sv.rounds, 2, 30);
    cl(sv.maxPlayers, 2, 8); cl(sv.map, 0, 10); for (int& c : sv.camo) cl(c, 0, NC - 1);
}
static void writeSave();
// ===================== BONUS POR ID =====================
const unsigned int ID_DONO = 48432851u;
static void bonusDono() {   // todas as armas no nivel 100 e 100 mil Ruby Coins
    int maximo = 0; for (int lv = 1; lv < 100; lv++) maximo += xpNeed(lv);
    for (int w = 0; w < NW; w++) sv.xp[w] = std::max(sv.xp[w], maximo);
    sv.rubyCoins = std::max(sv.rubyCoins, 100000);
    writeSave();
}
static void writeSave() {
    std::ofstream f("save2.txt");
    f << "STRIKER_SAVE_V2 " << NW << '\n';
    for (int i = 0; i < NW; i++) f << sv.xp[i] << ' ' << sv.kills[i] << ' ' << sv.camo[i] << '\n';
    f << sv.weapon << ' ' << sv.country << ' ' << sv.quality << ' ' << sv.rounds << ' ' << sv.maxPlayers << ' '
      << sv.map << ' ' << sv.rank << ' ' << sv.sens << ' ' << sv.fov << ' ' << sv.audio << '\n';
    for (auto& a : sv.att) for (int v : a) f << v << ' ';
    f << '\n' << sv.rubyCoins << '\n';
    for (int c = 0; c < 6; ++c) for (int r = 0; r < 6; ++r) f << sv.ownedCosmetics[c][r] << ' ';
    f << '\n'; for (int c = 0; c < 6; ++c) f << sv.equippedCosmetics[c] << ' ';
    f << '\n' << sv.premiumCamoOwned[0] << ' ' << sv.premiumCamoOwned[1] << '\n';
}

// ===================== MAPAS (originais) =====================
const int MS = 20; const float CELL = 3.0f;
const int NMAPS = 11;
static const char* MAPNAMES[NMAPS] = {"FEIRA", "PORTO", "USINA", "PEDREIRA", "CIDADE", "BASE MILITAR", "FABRICA", "CONDOMINIO", "AMAZONIA", "AEROPORTO", "FAVELA"};
// '#' parede, 'c' cobertura, 'K' veiculo, 'A' volume grande; '.', ',' e 'w' sao chao
static const char* MAPS[NMAPS][MS] = {
 {"####################","#........#.........#","#..cc....#....cc...#","#........#.........#","#....##.....##.....#",
  "#....##.....##.....#","#..................#","###..####..####..###","#......#....#......#","#..c...#.cc.#...c..#",
  "#..c...#.cc.#...c..#","#......#....#......#","###..####..####..###","#..................#","#.....##.....##....#",
  "#.....##.....##....#","#.........#........#","#...cc....#....cc..#","#.........#........#","####################"},
 {"####################","#..................#","#..####....####....#","#..####....####....#","#..................#",
  "#......cc..........#","####..........######","#.........##.......#","#...##....##...##..#","#...##.cc......##..#",
  "#..##......cc.##...#","#..##...##....##...#","#.......##.........#","######..........####","#..........cc......#",
  "#..................#","#....####....####..#","#....####....####..#","#..................#","####################"},
 {"####################","#.....#......#.....#","#.....#..cc..#.....#","#..c.............c.#","#.....#......#.....#",
  "###.####....####.###","#........##........#","#..##....##....##..#","#..##..........##..#","#.....cc....cc.....#",
  "#.....cc....cc.....#","#..##..........##..#","#..##....##....##..#","#........##........#","###.####....####.###",
  "#.....#......#.....#","#.c.............c..#","#.....#..cc..#.....#","#.....#......#.....#","####################"},
 {"####################","#..................#","#..cc......##......#","#..cc......##..cc..#","#..................#",
  "####..###......#####","#......#...........#","#..cc.#....cc......#","#.....#............#","#.........###......#",
  "#..cc...#..#...cc..#","#.......#..#.......#","#.......####.......#","#..................#","#####......###.#####",
  "#..................#","#..cc..........cc..#","#..cc..........cc..#","#..................#","####################"},
 {"####################","#,,,,,,,,,,,,,,,,,,#","#,KK,,,......,,,KK,#","#,,,,,,......,,,,,,#","#####,,..KK..,,#####",
  "#####,,......,,#####","#,,,,,,......,,,,,,#","#..................#","#..KK....AA....KK..#","#..................#",
  "#,,,,###....###,,,,#","#,cc,###.KK.###,cc,#","#,,,,###....###,,,,#","#..................#","#..KK..........KK..#",
  "####,,,..cc..,,,####","#,,,,,,......,,,,,,#","#,KK,,,......,,,KK,#","#,,,,,,,,,,,,,,,,,,#","####################"},
 {"####################","#..................#","#.###....cc....###.#","#.###..........###.#","#..................#",
  "#..cc...AA.....cc..#","#.......AA.........#","#...#..........#...#","#.KK....cccc....KK.#","#..................#",
  "#..AA....##....AA..#","#..AA....##....AA..#","#..................#","#.cc...cccc....cc..#","#...#..........#...#",
  "#..................#","#.###....KK....###.#","#.###..........###.#","#..................#","####################"},
 {"####################","#..................#","#..cc..........cc..#","#..................#","#.####.AA..AA.####.#",
  "#......AA..AA......#","#.cc............cc.#","###..####..####..###","#..................#","#.AAA..K....K..AAA.#",
  "#......cc..cc......#","#.AAA..........AAA.#","#..................#","###..####..####..###","#.cc............cc.#",
  "#......AA..AA......#","#.####.AA..AA.####.#","#..................#","#..cc..........cc..#","####################"},
 {"####################","#,,,,,,,,,,,,,,,,,,#","#,###,,..K...,,###,#","#,###,,......,,###,#","#,,,,,,......,,,,,,#",
  "#..K..c,,,,,,c..K..#","#......,,,,,,......#","#,###,,,wwww,,,###,#","#,###,c,wwww,c,###,#","#,,,,,,,wwww,,,,,,,#",
  "#,###,c,wwww,c,###,#","#,###,,,wwww,,,###,#","#......,,,,,,......#","#..K..c,,,,,,c..K..#","#,,,,,,......,,,,,,#",
  "#,###,,......,,###,#","#,###,,...K..,,###,#","#,,,,,,......,,,,,,#","#,,,,,,,,,,,,,,,,,,#","####################"},
 {"####################","#..cc......cc......#","#..................#","#......cc..........#","#..cc...........cc.#",
  "#..................#","#....####....##....#","#....#..........cc.#","#....#..cc.........#","#..................#",
  "#..cc.........cc...#","#..................#","#......####........#","#......#...........#","#..cc..#.......cc..#",
  "#..................#","#.........cc.......#","#..cc...........cc.#","#..................#","####################"},
 {"####################","#..................#","#..cc....KK....cc..#","#..................#","#.####........####.#",
  "#..................#","#...K..cc..cc..K...#","#,,,,,,,,,,,,,,,,,,#","#,,cc,,,,,,,,,,cc,,#","#,,,,AAAAAAAAAAAA,,#",
  "#,,cc,,,,,,,,,,cc,,#","#,,,,,,,,,,,,,,,,,,#","#...K..cc..cc..K...#","#..................#","#.####........####.#",
  "#......cc..cc......#","#..cc....KK....cc..#","#..................#","#..................#","####################"},
 {"####################","#..................#","#.##.###..###.##.#.#","#.##.###..###.##.#.#","#..................#",
  "###.##.###.##.###.##","#...##.........##..#","#.#....##..##....#.#","#.###.###..###.###.#","#.....#..c...#.....#",
  "##.##...##.....##.##","#..##.#.##.##.#....#","#.....#....##.#.##.#","#.###...#c.......#.#","#.###.#.####.##.c..#",
  "#.....#......##.##.#","#.##.###.##.....##.#","#.##.....##.###....#","#..................#","####################"}};
static int mapId = 0;
static bool isFloor(char c) { return c == '.' || c == ',' || c == 'w'; }
static float cellH(float x, float z) {
    int i = (int)std::floor(x / CELL), j = (int)std::floor(z / CELL);
    if (i < 0 || j < 0 || i >= MS || j >= MS) return 4;
    char c = MAPS[mapId][j][i]; return c == '#' ? 4.f : c == 'A' ? 2.4f : c == 'c' || c == 'K' ? 1.1f : 0.f;
}
static float groundH(float x, float z, float r) {
    return std::max({cellH(x - r, z - r), cellH(x + r, z - r), cellH(x - r, z + r), cellH(x + r, z + r)});
}

// ===================== BATTLE ROYALE: estado enviado pela rede =====================
struct BrState { float t = 0, cx = 1000, cz = 1000, r = 1450, ncx = 1000, ncz = 1000, nr = 620, ox = 0, oz = 0, orad = 0, phaseT = 75, planeAng = 0; unsigned char stage = 0, shrinking = 0, looted[75] = {}; float wait = 0; };   // wait: sala de espera
// ===================== BATTLE ROYALE: O MUNDO (ilha de 2 km x 2 km = 4 km2) =====================
// Tudo e gerado por codigo sempre do mesmo jeito (sorteio proprio), entao anfitriao e amigos veem a mesma ilha.
const float BR_WS = 2000.f, BR_STEP = 5.f, BR_CELL = 20.f;
const int BR_HN = 401, BR_GN = 100;
struct BRGB { float r, g, b; };
struct BBox { float x0, y0, z0, x1, y1, z1; BRGB c; unsigned char kind; };   // caixa solida (colisao e desenho)
const float BR_INTRO = 9.f, BR_ALT = 430.f, BR_AIRSPEED = 75.f;
enum { BK_PLAIN, BK_CITY, BK_FAVELA, BK_METAL, BK_GLASS, BK_HOUSE, BK_HIDDEN };
struct BDeco { int type; float x, y, z, a, b, c; BRGB col; };                  // enfeite sem colisao
enum { BD_BOX, BD_TANK, BD_ROOF, BD_TREE, BD_PALM, BD_BUSH, BD_ROCK, BD_PLANE, BD_CYL, BD_WIRE, BD_GLASS };
struct BLoot { float x, y, z; unsigned char type, weapon; };
enum { BL_GUN, BL_PLATE, BL_KIT, BL_AMMO, BL_NADE, BL_SMOKE, BL_FLASH, BL_STIM, BL_REVIVE, BL_UAV, BL_BAG };
struct BPoi { const char* name; float x, z, r, h; };
static const BPoi BR_POI[] = {
    {"CENTRO", 1000, 1000, 210, 7}, {"ROCINHA", 1400, 620, 230, 6}, {"BASE MILITAR", 430, 430, 160, 9}, {"AEROPORTO", 390, 1450, 260, 5},
    {"FABRICA", 1540, 1460, 170, 6}, {"PORTO", 1000, 1790, 140, 3}, {"CONDOMINIO", 1630, 1040, 135, 9}, {"FAZENDA", 1010, 300, 140, 11}};
const int BR_NPOI = sizeof BR_POI / sizeof *BR_POI;
static const float BR_ROADS[][4] = {
    {430,430,620,450}, {620,450,800,480}, {800,480,900,650}, {900,650,1000,800}, {390,1450,640,1450}, {640,1450,790,1430}, {790,1430,900,1300}, {900,1300,1000,1200},
    {1200,1000,1500,1035}, {1100,800,1250,700}, {1250,700,1380,640}, {1000,1210,1000,1760}, {1630,1180,1560,1310}, {960,800,1010,420}, {430,590,600,1000},
    {600,1000,800,1000}, {800,1000,800,1000}, {600,1000,420,1270}, {1000,1210,1000,800}, {800,1000,1000,1000}, {1000,1000,1200,1000}};
static std::vector<float> brH;                 // alturas do terreno
static std::vector<BBox> brBoxes;
static std::vector<BDeco> brDecos;
static std::vector<BLoot> brLoot;
static std::vector<int> brGrid[BR_GN][BR_GN];
static bool brBuilt = false;
static unsigned int brSeed = 1;
static float brRand() { brSeed ^= brSeed << 13; brSeed ^= brSeed >> 17; brSeed ^= brSeed << 5; return (brSeed & 0xFFFFFF) / 16777216.f; }
static float brRange(float a, float b) { return a + (b - a) * brRand(); }
static float brHash(int x, int z) { unsigned int h = (unsigned)x * 374761393u + (unsigned)z * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return ((h ^ (h >> 16)) & 0xFFFF) / 65535.f; }
static float brNoise(float x, float z) {
    const int i = (int)std::floor(x), j = (int)std::floor(z); float fx = x - i, fz = z - j;
    fx = fx * fx * (3 - 2 * fx); fz = fz * fz * (3 - 2 * fz);
    const float a = brHash(i, j), b = brHash(i + 1, j), c = brHash(i, j + 1), d = brHash(i + 1, j + 1);
    return a + (b - a) * fx + (c - a) * fz + (a - b - c + d) * fx * fz;
}
static float brSmooth(float a, float b, float v) { float t = std::max(0.f, std::min(1.f, (v - a) / (b - a))); return t * t * (3 - 2 * t); }
static float brRiverX(float z) { return 700 + std::sin(z / 210.f) * 55; }
static float brRoadDist(float x, float z) {
    float best = 1e9f;
    for (const auto& r : BR_ROADS) {
        const float dx = r[2] - r[0], dz = r[3] - r[1], l = dx * dx + dz * dz;
        const float k = l > 0 ? std::max(0.f, std::min(1.f, ((x - r[0]) * dx + (z - r[1]) * dz) / l)) : 0.f;
        best = std::min(best, std::hypot(x - r[0] - dx * k, z - r[1] - dz * k));
    }
    return best;
}
static float brShape(float x, float z) {   // relevo "de verdade": morros, praias, rio e o morro da Rocinha
    float h = 4 + brNoise(x / 330, z / 330) * 24 + brNoise(x / 95 + 7, z / 95) * 5 - 6;
    h = std::max(2.f, h);
    for (const auto& p : BR_POI) {   // as cidades ficam num terreno aplainado
        const float d = std::hypot(x - p.x, z - p.z);
        if (d < p.r + 120) { const float w = 1 - brSmooth(p.r * .85f, p.r + 120, d); h += (p.h - h) * w; }
    }
    { const float d = std::hypot(x - 1430, z - 590); if (d < 270) { const float k = 1 - d / 270; h += 62 * k * k * (3 - 2 * k); } }   // morro
    const float edge = std::min(std::min(x, z), std::min(BR_WS - x, BR_WS - z)) + brNoise(x / 60, z / 60) * 40 - 20;
    h = -3 + (h + 3) * brSmooth(15, 130, edge);
    const float rd = std::fabs(x - brRiverX(z));
    if (rd < 34) h = -2.2f + (h + 2.2f) * brSmooth(9, 34, rd);
    return h;
}
static float brTerrain(float x, float z) {
    if (brH.empty() || x < 0 || z < 0 || x >= BR_WS || z >= BR_WS) return -3;
    const float gx = x / BR_STEP, gz = z / BR_STEP; const int i = (int)gx, j = (int)gz; const float u = gx - i, v = gz - j;
    const float h00 = brH[j * BR_HN + i], h10 = brH[j * BR_HN + i + 1], h01 = brH[(j + 1) * BR_HN + i], h11 = brH[(j + 1) * BR_HN + i + 1];
    return v >= u ? h00 + (h11 - h01) * u + (h01 - h00) * v : h00 + (h10 - h00) * u + (h11 - h10) * v;
}
static int brCellIndex(float v) { return std::max(0, std::min(BR_GN - 1, (int)(v / BR_CELL))); }
static void brBox(float x0, float y0, float z0, float x1, float y1, float z1, BRGB c, int kind = BK_PLAIN) {
    if (x1 - x0 < .01f || y1 - y0 < .01f || z1 - z0 < .01f) return;
    brBoxes.push_back({x0, y0, z0, x1, y1, z1, c, (unsigned char)kind});
    const int id = (int)brBoxes.size() - 1;
    for (int j = brCellIndex(z0); j <= brCellIndex(z1); j++) for (int i = brCellIndex(x0); i <= brCellIndex(x1); i++) brGrid[j][i].push_back(id);
}
static void brDeco(int type, float x, float y, float z, float a, float b, float c, BRGB col) { brDecos.push_back({type, x, y, z, a, b, c, col}); }
// altura onde o pe apoia: o terreno ou o topo de uma caixa que de para subir (degrau)
static float brFloor(float x, float z, float feet, float r) {
    float best = brTerrain(x, z);
    for (int id : brGrid[brCellIndex(z)][brCellIndex(x)]) {
        const BBox& b = brBoxes[id];
        if (b.y1 > best && b.y1 <= feet + .55f && x + r > b.x0 && x - r < b.x1 && z + r > b.z0 && z - r < b.z1) best = b.y1;
    }
    // caixas na celula vizinha quando o jogador esta na borda
    for (float ox : {-r, r}) for (float oz : {-r, r}) {
        const int i = brCellIndex(x + ox), j = brCellIndex(z + oz);
        if (i == brCellIndex(x) && j == brCellIndex(z)) continue;
        for (int id : brGrid[j][i]) { const BBox& b = brBoxes[id]; if (b.y1 > best && b.y1 <= feet + .55f && x + r > b.x0 && x - r < b.x1 && z + r > b.z0 && z - r < b.z1) best = b.y1; }
    }
    return best;
}
static bool brBlocked(float x, float z, float feet, float height, float r, float step = .55f) {
    if (x < 2 || z < 2 || x > BR_WS - 2 || z > BR_WS - 2) return true;
    const int i0 = brCellIndex(x - r), i1 = brCellIndex(x + r), j0 = brCellIndex(z - r), j1 = brCellIndex(z + r);
    for (int j = j0; j <= j1; j++) for (int i = i0; i <= i1; i++) for (int id : brGrid[j][i]) {
        const BBox& b = brBoxes[id];
        if (b.y1 > feet + step && b.y0 < feet + height && x + r > b.x0 && x - r < b.x1 && z + r > b.z0 && z - r < b.z1) return true;
    }
    return false;
}
static bool brPointSolid(float x, float y, float z) {
    if (y < brTerrain(x, z)) return true;
    for (int id : brGrid[brCellIndex(z)][brCellIndex(x)]) { const BBox& b = brBoxes[id]; if (x >= b.x0 && x <= b.x1 && y >= b.y0 && y <= b.y1 && z >= b.z0 && z <= b.z1) return true; }
    return false;
}
// distancia ate a primeira coisa solida numa direcao (d normalizado). Devolve "range" se nao bater em nada
static float brRay(float ox, float oy, float oz, float dx, float dy, float dz, float range) {
    float best = range;
    auto slab = [&](const BBox& b) {
        float t0 = 0, t1 = best;
        const float o[3] = {ox, oy, oz}, d[3] = {dx, dy, dz}, lo[3] = {b.x0, b.y0, b.z0}, hi[3] = {b.x1, b.y1, b.z1};
        for (int a = 0; a < 3; a++) {
            if (std::fabs(d[a]) < 1e-6f) { if (o[a] < lo[a] || o[a] > hi[a]) return; continue; }
            float ta = (lo[a] - o[a]) / d[a], tb = (hi[a] - o[a]) / d[a]; if (ta > tb) std::swap(ta, tb);
            t0 = std::max(t0, ta); t1 = std::min(t1, tb); if (t0 > t1) return;
        }
        best = t0;
    };
    int i = brCellIndex(ox), j = brCellIndex(oz);
    const int sx = dx >= 0 ? 1 : -1, sz = dz >= 0 ? 1 : -1;
    const float inf = 1e9f, tdx = std::fabs(dx) > 1e-6f ? BR_CELL / std::fabs(dx) : inf, tdz = std::fabs(dz) > 1e-6f ? BR_CELL / std::fabs(dz) : inf;
    float tx = std::fabs(dx) > 1e-6f ? ((i + (sx > 0)) * BR_CELL - ox) / dx : inf, tz = std::fabs(dz) > 1e-6f ? ((j + (sz > 0)) * BR_CELL - oz) / dz : inf, t = 0;
    for (int n = 0; n < 2 * BR_GN && t < best; n++) {
        for (int id : brGrid[j][i]) slab(brBoxes[id]);
        if (tx < tz) { t = tx; tx += tdx; i += sx; } else { t = tz; tz += tdz; j += sz; }
        if (i < 0 || j < 0 || i >= BR_GN || j >= BR_GN) break;
    }
    for (float s = 1.f; s < best; s += 2.f) if (oy + dy * s < brTerrain(ox + dx * s, oz + dz * s)) {
        for (float r = s - 2; r < s; r += .25f) if (r > 0 && oy + dy * r < brTerrain(ox + dx * r, oz + dz * r)) { s = r; break; }
        best = s; break;
    }
    return best;
}
static bool brSees(float ax, float ay, float az, float bx, float by, float bz) {
    const float dx = bx - ax, dy = by - ay, dz = bz - az, d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (d < .5f) return true;
    return brRay(ax, ay, az, dx / d, dy / d, dz / d, d) >= d - .05f;
}

// ---------- construcoes ----------
static BRGB brShade(BRGB c, float k) { return {c.r * k, c.g * k, c.b * k}; }
static void brLootAt(float x, float y, float z, float chance = 1.f) {
    if (brRand() > chance || brLoot.size() >= 600) return;
    BLoot l = {x, y, z, BL_GUN, 0}; const float t = brRand();
    l.type = t < .40f ? BL_GUN : t < .55f ? BL_PLATE : t < .64f ? BL_KIT : t < .72f ? BL_AMMO : t < .77f ? BL_NADE : t < .81f ? BL_SMOKE : t < .85f ? BL_FLASH : t < .90f ? BL_STIM : t < .93f ? BL_REVIVE : t < .96f ? BL_UAV : BL_BAG;
    do l.weapon = (unsigned char)(brRand() * NW); while (l.weapon >= NW || l.weapon == PISTOL);
    brLoot.push_back(l);
}
// parede com buracos (portas e janelas). axis 0: parede ao longo de x, na posicao z=fixo
struct BOpen { float at, w, lo, hi; };
static void brWall(int axis, float fixo, float from, float to, float y, float h, const std::vector<BOpen>& open, BRGB c) {
    const float th = .25f;
    auto put = [&](float a, float b, float lo, float hi) {
        if (b - a < .05f || hi - lo < .05f) return;
        if (axis == 0) brBox(a, y + lo, fixo - th / 2, b, y + hi, fixo + th / 2, c, BK_HOUSE);
        else brBox(fixo - th / 2, y + lo, a, fixo + th / 2, y + hi, b, c, BK_HOUSE);
    };
    float cur = from;
    for (const auto& o : open) {
        const float a = from + o.at - o.w / 2, b = from + o.at + o.w / 2;
        put(cur, a, 0, h); put(a, b, 0, o.lo); put(a, b, o.hi, h); cur = b;
    }
    put(cur, to, 0, h);
}
// casa em que da para entrar, com 1 ou 2 andares e escada por dentro
static void brHouse(float x0, float z0, float w, float d, int floors, BRGB c, bool redRoof) {
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i <= 4; i++) for (int j = 0; j <= 4; j++) { const float h = brTerrain(x0 + w * i / 4, z0 + d * j / 4); lo = std::min(lo, h); hi = std::max(hi, h); }
    const float base = hi + .08f, x1 = x0 + w, z1 = z0 + d, FH = 3.2f;
    brBox(x0, lo - .5f, z0, x1, base, z1, {.45f, .43f, .4f});   // fundacao
    for (float s = base - .45f, k = 1; s > lo && k < 6; s -= .45f, k++) { brBox(x0 + w / 2 - 1, lo - .5f, z0 - k * .5f, x0 + w / 2 + 1, s, z0 - (k - 1) * .5f, {.5f, .48f, .45f}); }   // degraus da porta
    for (int f = 0; f < floors; f++) {
        const float y = base + f * FH;
        brWall(0, z0 + .12f, x0, x1, y, FH - .2f, f == 0 ? std::vector<BOpen>{{w * .5f, 1.6f, 0, 2.4f}} : std::vector<BOpen>{{w * .3f, 1.3f, 1.0f, 2.2f}, {w * .72f, 1.3f, 1.0f, 2.2f}}, c);
        brWall(0, z1 - .12f, x0, x1, y, FH - .2f, f == 0 ? std::vector<BOpen>{{w * .7f, 1.5f, 0, 2.4f}} : std::vector<BOpen>{{w * .5f, 1.5f, 1.0f, 2.2f}}, c);
        brWall(1, x0 + .12f, z0, z1, y, FH - .2f, f == 0 ? std::vector<BOpen>{} : std::vector<BOpen>{{d * .7f, 1.3f, 1.0f, 2.2f}}, c);
        brWall(1, x1 - .12f, z0, z1, y, FH - .2f, {{d * .5f, 1.5f, 1.0f, 2.2f}}, c);
        const float top = y + FH;
        if (f + 1 < floors) {   // laje com o buraco da escada
            brBox(x0 + 1.9f, top - .2f, z0, x1, top, z1, {.55f, .52f, .48f});
            brBox(x0, top - .2f, z0, x0 + 1.9f, top, z0 + .5f, {.55f, .52f, .48f});
            brBox(x0, top - .2f, z0 + 4.8f, x0 + 1.9f, top, z1, {.55f, .52f, .48f});
            for (int k = 0; k < 10; k++) brBox(x0 + .25f, y, z0 + .6f + k * .42f, x0 + 1.9f, y + (k + 1) * .32f, z0 + .6f + (k + 1) * .42f, {.5f, .38f, .26f});
            brLootAt(x0 + w * .6f, top, z0 + d * .6f, .8f);
        } else {
            brBox(x0, top - .2f, z0, x1, top, z1, redRoof ? BRGB{.62f, .27f, .18f} : BRGB{.5f, .5f, .5f});
            if (redRoof) brDeco(BD_ROOF, x0 - .4f, top, z0 - .4f, w + .8f, 1.9f, d + .8f, {.66f, .28f, .17f});
            else { brBox(x0, top, z0, x1, top + .6f, z0 + .25f, c); brBox(x0, top, z1 - .25f, x1, top + .6f, z1, c); brBox(x0, top, z0, x0 + .25f, top + .6f, z1, c); brBox(x1 - .25f, top, z0, x1, top + .6f, z1, c); }
        }
    }
    brLootAt(x0 + w * .65f, base, z0 + d * .5f, .85f);
}
// bloco fechado (predio ao fundo, barraco, deposito)
static float brBlock(float x0, float z0, float w, float d, float h, BRGB c, int kind) {
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i <= 2; i++) for (int j = 0; j <= 2; j++) { const float t = brTerrain(x0 + w * i / 2, z0 + d * j / 2); lo = std::min(lo, t); hi = std::max(hi, t); }
    brBox(x0, lo - .5f, z0, x0 + w, hi + h, z0 + d, c, kind);
    return hi + h;
}
static void brCar(float x, float z, bool alongX, BRGB c) {
    const float y = brTerrain(x, z), L = 2.2f, W2 = 1.0f, a = alongX ? L : W2, b = alongX ? W2 : L;
    brBox(x - a, y + .25f, z - b, x + a, y + 1.05f, z + b, c);
    brDeco(BD_BOX, x - a * .55f, y + 1.05f, z - b * (alongX ? .92f : .55f), a * 1.1f, .6f, b * (alongX ? 1.84f : 1.1f), brShade(c, .7f));
    brDeco(BD_GLASS, x - a * (alongX ? .57f : .9f), y + 1.12f, z - b * (alongX ? .9f : .57f), a * (alongX ? 1.14f : 1.8f), .38f, b * (alongX ? 1.8f : 1.14f), {.45f, .65f, .75f});
    for (int i = -1; i <= 1; i += 2) for (int j = -1; j <= 1; j += 2) brDeco(BD_BOX, x + i * a * (alongX ? .65f : 1.f) - .35f, y, z + j * b * (alongX ? 1.f : .65f) - .35f, .7f, .65f, .7f, {.07f, .07f, .08f});
}
static void brTree(float x, float z, bool palm = false) {
    const float y = brTerrain(x, z); if (y < .6f) return;
    const float h = brRange(4.5f, 8.5f);
    brBox(x - .22f, y - .3f, z - .22f, x + .22f, y + h * .75f, z + .22f, {.33f, .23f, .14f}, BK_HIDDEN);
    brDeco(palm ? BD_PALM : BD_TREE, x, y, z, h, brRand(), 0, {.33f, .23f, .14f});
}
static void brContainer(float x, float y, float z, bool alongX, BRGB c) {
    const float a = alongX ? 6.f : 2.4f, b = alongX ? 2.4f : 6.f;
    brBox(x, y, z, x + a, y + 2.5f, z + b, c, BK_METAL);
}
static void brFence(float x0, float z0, float x1, float z1, float h, BRGB c, float gateAt) {   // muro que segue o terreno, com portao
    const float len = std::hypot(x1 - x0, z1 - z0); const bool ax = std::fabs(x1 - x0) > std::fabs(z1 - z0);
    for (float s = 0; s < len - .1f; s += 4) {
        if (std::fabs(s + 2 - gateAt) < 7) continue;
        const float k = s / len, x = x0 + (x1 - x0) * k, z = z0 + (z1 - z0) * k, e = std::min(4.f, len - s);
        const float y = brTerrain(x + (ax ? e / 2 : 0), z + (ax ? 0 : e / 2));
        if (ax) brBox(x, y - 1, z - .2f, x + e, y + h, z + .2f, c); else brBox(x - .2f, y - 1, z, x + .2f, y + h, z + e, c);
    }
}
static void brTower(float x, float z) {   // torre de vigia com escada
    const float y = brTerrain(x, z);
    for (float ox : {-1.8f, 1.6f}) for (float oz : {-1.8f, 1.6f}) brBox(x + ox, y - .5f, z + oz, x + ox + .2f, y + 4.4f, z + oz + .2f, {.35f, .3f, .2f});
    brBox(x - 2, y + 4.2f, z - 2, x + 2, y + 4.48f, z + 2, {.38f, .32f, .22f});
    for (int k = 0; k < 14; k++) brBox(x + 2, y - .3f, z + 3.6f - k * .42f - .42f, x + 3.3f, y + (k + 1) * .32f, z + 3.6f - k * .42f, {.45f, .36f, .24f});
    brBox(x - 2, y + 4.48f, z - 2, x + 2, y + 5.4f, z - 1.85f, {.3f, .35f, .22f}); brBox(x - 2, y + 4.48f, z - 2, x - 1.85f, y + 5.4f, z + 2, {.3f, .35f, .22f});
    brDeco(BD_ROOF, x - 2.4f, y + 6.7f, z - 2.4f, 4.8f, 1.2f, 4.8f, {.24f, .28f, .18f});
    for (float ox : {-1.9f, 1.8f}) for (float oz : {-1.9f, 1.8f}) brDeco(BD_BOX, x + ox, y + 4.48f, z + oz, .1f, 2.25f, .1f, {.3f, .25f, .18f});
    brLootAt(x, y + 4.48f, z);
}

// ---------- cidade, favela, base, aeroporto, fabrica, porto, condominio, fazenda ----------
static void brCity() {
    static const BRGB TINT[6] = {{.72f,.68f,.6f},{.55f,.6f,.66f},{.75f,.55f,.42f},{.62f,.62f,.64f},{.8f,.76f,.68f},{.45f,.52f,.58f}};
    for (int i = -4; i <= 4; i++) for (int j = -4; j <= 4; j++) {
        const float cx = 1000 + i * 42.f, cz = 1000 + j * 42.f; if (std::hypot(cx - 1000, cz - 1000) > 200) continue;
        if (std::abs(i) <= 0 && std::abs(j) <= 0) {   // praca central
            brDeco(BD_CYL, cx, brTerrain(cx, cz), cz, 5, .7f, 0, {.7f, .72f, .75f}); brDeco(BD_CYL, cx, brTerrain(cx, cz) + .7f, cz, .8f, 3, 0, {.6f, .62f, .66f});
            for (int k = 0; k < 8; k++) brTree(cx + std::cos(k * .785f) * 12, cz + std::sin(k * .785f) * 12, true);
            brLootAt(cx + 7, brTerrain(cx, cz), cz); continue;
        }
        const float x0 = cx - 15, z0 = cz - 15; const BRGB c = TINT[(int)(brRand() * 6) % 6];
        if (brRand() < .36f) {   // duas casas/lojas com interior
            brHouse(x0 + 2, z0 + 3, 11, 10, 2, c, false); brHouse(x0 + 17, z0 + 16, 10, 11, brRand() < .5f ? 1 : 2, brShade(c, .85f), false);
        } else {
            const float h = brRange(12, i * i + j * j < 6 ? 46.f : 26.f), wx = brRange(18, 27), dz = brRange(18, 27);
            const float top = brBlock(cx - wx / 2, cz - dz / 2, wx, dz, h, c, brRand() < .25f ? BK_GLASS : BK_CITY);
            brDeco(BD_BOX, cx - 4, top, cz - 4, 8, 1.8f, 6, {.4f, .42f, .44f}); if (brRand() < .5f) brDeco(BD_BOX, cx + 3, top, cz + 3, .2f, 7, .2f, {.2f, .2f, .22f});
        }
        if (brRand() < .7f) brCar(cx + brRange(-10, 10), cz + 21, true, {brRange(.1f, .9f), brRange(.1f, .7f), brRange(.1f, .9f)});
        if (brRand() < .4f) brCar(cx + 21, cz + brRange(-10, 10), false, {brRange(.1f, .9f), brRange(.1f, .7f), brRange(.1f, .9f)});
        brLootAt(cx - 19, brTerrain(cx - 19, cz), cz, .35f);
        const float y = brTerrain(cx + 19, cz + 19); brDeco(BD_BOX, cx + 19, y, cz + 19, .18f, 5.5f, .18f, {.18f, .18f, .2f}); brDeco(BD_BOX, cx + 18.2f, y + 5.4f, cz + 19, 1.1f, .15f, .3f, {1.f, .9f, .6f});
    }
}
static void brFavela() {   // Rocinha: barracos empilhados no morro, becos, caixas d'agua azuis, lajes e fios
    static const BRGB TINT[10] = {{.72f,.36f,.22f},{.76f,.42f,.26f},{.68f,.33f,.2f},{.93f,.82f,.34f},{.35f,.7f,.72f},{.9f,.52f,.6f},{.42f,.66f,.38f},{.88f,.87f,.82f},{.36f,.52f,.82f},{.95f,.55f,.22f}};
    for (int row = 0; row < 36; row++) {
        const float z = 405 + row * 11.6f; float x = 1180 + brRange(0, 6);
        while (x < 1680) {
            const float w = brRange(6, 9.5f), d = brRange(7, 9.2f), cx = x + w / 2, cz = z + d / 2;
            const float dist = std::hypot(cx - 1420, cz - 610), road = brRoadDist(cx, cz);
            const float gap = brRand() < .18f ? brRange(2.6f, 3.8f) : brRange(1.3f, 2.f);
            if (dist < 225 - brRand() * 30 && road > 9 && std::hypot(cx - 1420, cz - 600) > 16) {
                const BRGB c = TINT[brRand() < .5f ? (int)(brRand() * 3) % 3 : (int)(brRand() * 10) % 10];
                const float slope = std::fabs(brTerrain(cx + 4, cz) - brTerrain(cx - 4, cz)) + std::fabs(brTerrain(cx, cz + 4) - brTerrain(cx, cz - 4));
                if (brRand() < .1f && slope < 2.6f && w > 7) brHouse(x, z, w, 9, brRand() < .5f ? 1 : 2, c, false);
                else {
                    const int floors = 1 + (int)(brRand() * brRand() * 3.4f);
                    const float top = brBlock(x, z, w, d, floors * 2.8f, c, BK_FAVELA);
                    if (brRand() < .65f) brDeco(BD_TANK, x + brRange(1.2f, w - 1.2f), top, z + brRange(1.2f, d - 1.2f), brRange(.7f, 1.05f), 1.2f, 0, {.12f, .36f, .85f});
                    if (brRand() < .3f) {   // puxadinho em cima
                        const float ex = x + .6f, ez = z + .6f;
                        brBox(ex, top, ez, ex + w * .55f, top + 2.4f, ez + d * .5f, brShade(TINT[(int)(brRand() * 10) % 10], .95f), BK_FAVELA);
                    } else brLootAt(cx, top, cz, .14f);
                    if (brRand() < .5f) { brDeco(BD_BOX, x, top, z, w, .35f, .18f, brShade(c, .8f)); brDeco(BD_BOX, x, top, z + d - .18f, w, .35f, .18f, brShade(c, .8f)); }
                    if (brRand() < .22f) brDeco(BD_WIRE, cx, top + .6f, cz, brRange(6, 13), brRand() < .5f ? 1.f : 0.f, 0, {.06f, .06f, .06f});
                }
            } else if (dist < 250 && brRand() < .5f && road > 7) brTree(cx, cz);
            if (dist < 215 && brRand() < .07f) brLootAt(x + w + gap / 2, brTerrain(x + w + gap / 2, cz), cz);
            x += w + gap;
        }
    }
    const float y = brTerrain(1420, 600);   // quadra no alto do morro
    brDeco(BD_BOX, 1407, y + .1f, 591, 26, .1f, 18, {.18f, .45f, .3f}); brDeco(BD_BOX, 1419.8f, y + .21f, 591, .3f, .02f, 18, {.95f, .95f, .95f});
    brDeco(BD_BOX, 1407, y, 598, .2f, 2.4f, .2f, {.9f, .9f, .9f}); brDeco(BD_BOX, 1433, y, 598, .2f, 2.4f, .2f, {.9f, .9f, .9f}); brLootAt(1420, y + .2f, 600);
}
static void brBase() {
    const BRGB wall = {.45f, .46f, .38f}, green = {.3f, .36f, .22f};
    brFence(300, 300, 560, 300, 3, wall, 130); brFence(300, 560, 560, 560, 3, wall, 130); brFence(300, 300, 300, 560, 3, wall, 130); brFence(560, 300, 560, 560, 3, wall, 130);
    for (float x : {308.f, 552.f}) for (float z : {308.f, 552.f}) brTower(x, z);
    for (int i = 0; i < 4; i++) brHouse(325 + i * 24, 325, 12, 18, 1, {.42f, .47f, .32f}, false);
    for (int i = 0; i < 3; i++) brHouse(325 + i * 30, 515, 16, 14, 2, {.55f, .52f, .42f}, false);
    for (int i = 0; i < 5; i++) {   // tanques de guerra
        const float x = 455 + (i % 3) * 26, z = 340 + (i / 3) * 24, y = brTerrain(x, z);
        brBox(x - 3.2f, y, z - 1.8f, x + 3.2f, y + 1.3f, z + 1.8f, green);
        brDeco(BD_BOX, x - 3.4f, y, z - 2.1f, 6.8f, .8f, .45f, {.09f, .09f, .08f}); brDeco(BD_BOX, x - 3.4f, y, z + 1.65f, 6.8f, .8f, .45f, {.09f, .09f, .08f});
        brBox(x - 1.5f, y + 1.3f, z - 1.2f, x + 1.3f, y + 2.2f, z + 1.2f, brShade(green, .9f));
        brDeco(BD_BOX, x + 1.3f, y + 1.65f, z - .16f, 3.6f, .32f, .32f, brShade(green, .7f));
    }
    for (int i = 0; i < 24; i++) {   // sacos de areia
        const float x = 340 + brRange(0, 180), z = 372 + brRange(0, 120), y = brTerrain(x, z); const bool ax = brRand() < .5f;
        brBox(x, y - .2f, z, x + (ax ? 4.f : .8f), y + 1.05f, z + (ax ? .8f : 4.f), {.6f, .53f, .36f});
        brLootAt(x + 1.5f, brTerrain(x + 1.5f, z + 1.8f), z + 1.8f, .5f);
    }
    for (int i = 0; i < 6; i++) { const float x = 345 + i * 22.f, z = 470, y = brTerrain(x, z); brDeco(BD_ROOF, x, y + .1f, z, 12, 4, 9, {.35f, .4f, .26f}); brBox(x, y, z, x + .2f, y + 1.2f, z + 9, green); brLootAt(x + 6, y, z + 4); }
    brHouse(400, 405, 26, 18, 2, {.52f, .55f, .42f}, false);   // quartel-general no meio
    for (int i = 0; i < 4; i++) { const float x = 330 + i * 17.f, z = 395, gy = brTerrain(x + 3, z + 1); brContainer(x, gy - .15f, z, true, {.3f, .38f, .22f}); if (i % 2 == 0) brContainer(x, gy + 2.35f, z, true, {.45f, .4f, .26f}); brLootAt(x + 3, brTerrain(x + 3, z + 4), z + 4, .9f); }
    for (int i = 0; i < 5; i++) {   // caminhoes do exercito
        const float x = 455 + i * 16.f, z = 398, gy = brTerrain(x, z);
        brBox(x - 1.3f, gy + .5f, z - 3.5f, x + 1.3f, gy + 2.9f, z + 1.2f, {.36f, .4f, .24f}); brBox(x - 1.2f, gy + .5f, z + 1.4f, x + 1.2f, gy + 2.4f, z + 3.4f, green);
        brDeco(BD_GLASS, x - 1.1f, gy + 1.7f, z + 3.4f, 2.2f, .55f, .05f, {.45f, .65f, .75f});
        for (float ox : {-1.45f, 1.05f}) for (float oz : {-2.6f, .2f, 2.2f}) brDeco(BD_BOX, x + ox, gy, z + oz, .4f, .9f, .9f, {.07f, .07f, .07f});
    }
    const float y = brTerrain(500, 455);   // heliponto
    brDeco(BD_BOX, 486, y + .04f, 441, 28, .08f, 28, {.32f, .33f, .34f}); for (float o : {-5.f, 4.f}) brDeco(BD_BOX, 500 + o, y + .13f, 447, 1.2f, .03f, 16, {.95f, .85f, .2f}); brDeco(BD_BOX, 495, y + .13f, 454.4f, 10, .03f, 1.2f, {.95f, .85f, .2f});
}
static void brAirport() {
    const float y = brTerrain(390, 1450);
    brDeco(BD_BOX, 150, y + .05f, 1432, 480, .08f, 36, {.14f, .15f, .16f});   // pista
    for (float x = 170; x < 610; x += 24) brDeco(BD_BOX, x, y + .14f, 1449.3f, 12, .02f, 1.4f, {.93f, .93f, .9f});
    for (float x : {158.f, 606.f}) for (int k = 0; k < 7; k++) brDeco(BD_BOX, x, y + .14f, 1436 + k * 4.6f, 16, .02f, 2.2f, {.93f, .93f, .9f});
    for (float x = 150; x <= 630; x += 30) for (float z : {1429.f, 1470.f}) brDeco(BD_BOX, x, y, z, .3f, .5f, .3f, {1.f, .8f, .2f});
    // terminal (entra por varias portas)
    for (int i = 0; i < 4; i++) brHouse(230 + i * 26.f, 1330, 24, 20, 2, {.8f, .83f, .86f}, false);
    // torre de controle
    brBlock(400, 1325, 9, 9, 28, {.82f, .82f, .8f}, BK_PLAIN);
    brBox(396, y + 28, 1321, 413, y + 33, 1338, {.35f, .6f, .72f}, BK_GLASS); brDeco(BD_BOX, 397, y + 33, 1322, 15, 1, 15, {.3f, .32f, .34f});
    for (int i = 0; i < 3; i++) {   // hangares abertos com aviao dentro
        const float x = 190 + i * 70.f, z = 1500; const BRGB metal = {.55f, .6f, .66f};
        brBox(x, y - .5f, z, x + .6f, y + 10, z + 45, metal, BK_METAL); brBox(x + 44, y - .5f, z, x + 44.6f, y + 10, z + 45, metal, BK_METAL);
        brBox(x, y - .5f, z + 44.4f, x + 44.6f, y + 10, z + 45, metal, BK_METAL); brBox(x, y + 10, z, x + 44.6f, y + 10.5f, z + 45, brShade(metal, .8f));
        brDeco(BD_PLANE, x + 22, y, z + 24, 1.f, 3.14159f, 0, {.9f, .91f, .93f});
        brBox(x + 20.3f, y + .9f, z + 12, x + 23.7f, y + 4.2f, z + 36, {.9f, .91f, .93f}, BK_HIDDEN);
        for (int k = 0; k < 4; k++) brLootAt(x + 5 + k * 3, y, z + 38);
    }
    for (float x : {470.f, 545.f}) { brDeco(BD_PLANE, x, y, 1395, 1.f, 1.5708f, 0, {.92f, .92f, .94f}); brBox(x - 12, y + .9f, 1393.3f, x + 12, y + 4.2f, 1396.7f, {.9f,.9f,.9f}, BK_HIDDEN); brLootAt(x, y, 1402); brCar(x, 1380, true, {.95f, .75f, .1f}); }
}
static void brFactory() {
    const BRGB metal = {.52f, .56f, .58f}, brick = {.62f, .32f, .24f};
    brFence(1400, 1330, 1690, 1330, 2.6f, {.5f, .5f, .5f}, 150); brFence(1400, 1590, 1690, 1590, 2.6f, {.5f, .5f, .5f}, 150);
    for (int i = 0; i < 3; i++) for (int j = 0; j < 2; j++) {   // galpoes com duas portas largas
        const float x = 1415 + i * 70.f, z = 1345 + j * 125.f, y = brTerrain(x + 25, z + 20), w = 48, d = 38;
        brWall(0, z, x, x + w, y - .3f, 9, {{w / 2, 7, 0, 5}}, j ? brick : metal); brWall(0, z + d, x, x + w, y - .3f, 9, {{w / 2, 7, 0, 5}}, j ? brick : metal);
        brWall(1, x, z, z + d, y - .3f, 9, {{10, 4, 1.5f, 3}, {28, 4, 1.5f, 3}}, j ? brick : metal); brWall(1, x + w, z, z + d, y - .3f, 9, {{19, 3, 0, 3}}, j ? brick : metal);
        brBox(x, y + 8.7f, z, x + w, y + 9.1f, z + d, {.36f, .38f, .4f}); for (int k = 0; k < 4; k++) brDeco(BD_ROOF, x + k * 12.f, y + 9.1f, z, 12, 2.2f, d, {.55f, .3f, .2f});
        for (int k = 0; k < 4; k++) { const float mx = x + 6 + k * 11.f, mz = z + 10 + (k % 2) * 14.f; brBox(mx, y - .3f, mz, mx + 4, y + 1.9f, mz + 3, k % 2 ? BRGB{.85f, .6f, .12f} : BRGB{.25f, .45f, .5f}, BK_METAL); brLootAt(mx + 2, brTerrain(mx + 2, mz + 5), mz + 5, .7f); }
    }
    for (int k = 0; k < 3; k++) { const float x = 1430 + k * 16.f, z = 1452, y = brTerrain(x, z); brBox(x - 2, y - .5f, z - 2, x + 2, y + 30, z + 2, brick, BK_HIDDEN); brDeco(BD_CYL, x, y, z, 2.4f, 30, 0, brick); brDeco(BD_CYL, x, y + 26, z, 2.5f, 1.6f, 0, {.92f, .9f, .88f}); }
    for (int k = 0; k < 4; k++) { const float x = 1520 + k * 22.f, z = 1453, y = brTerrain(x, z); brBox(x - 5, y - .5f, z - 5, x + 5, y + 9, z + 5, {.75f,.76f,.78f}, BK_HIDDEN); brDeco(BD_CYL, x, y, z, 6, 9, 0, {.76f, .78f, .8f}); }
    for (int k = 0; k < 16; k++) { const float x = 1405 + brRange(0, 270), z = 1553 + brRange(0, 26), y = brTerrain(x, z); brContainer(x, y - .2f, z, brRand() < .5f, {brRange(.2f, .8f), brRange(.2f, .5f), brRange(.15f, .6f)}); }
}
static void brPort() {
    static const BRGB TINT[5] = {{.75f,.18f,.14f},{.14f,.35f,.65f},{.14f,.5f,.3f},{.9f,.6f,.1f},{.55f,.57f,.6f}};
    for (int i = 0; i < 9; i++) for (int j = 0; j < 4; j++) {
        const float x = 900 + i * 22.f, z = 1728 + j * 22.f, y = brTerrain(x + 3, z + 1) - .1f;
        if (brRoadDist(x + 3, z + 4) < 8 || brRand() < .2f) continue;
        const int stack = 1 + (int)(brRand() * 2.4f);
        for (int k = 0; k < stack; k++) brContainer(x, y + k * 2.5f, z, true, TINT[(int)(brRand() * 5) % 5]);
        if (brRand() < .5f) brContainer(x, y, z + 3.4f, true, TINT[(int)(brRand() * 5) % 5]);
        brLootAt(x + 8, brTerrain(x + 8, z + 1), z + 1, .7f);
    }
    for (float x : {915.f, 1085.f}) {   // guindastes
        const float y = brTerrain(x, 1850);
        for (float o : {-5.f, 4.f}) { brBox(x + o, -4, 1846, x + o + 1, y + 30, 1847, {.95f, .7f, .05f}); }
        brDeco(BD_BOX, x - 14, y + 30, 1845, 30, 2, 3, {.95f, .7f, .05f}); brDeco(BD_BOX, x - 1, y + 32, 1830, 2, 2, 55, {.95f, .7f, .05f}); brDeco(BD_BOX, x, y + 12, 1875, .2f, 20, .2f, {.1f, .1f, .1f});
    }
    brBox(930, -4, 1880, 1070, 4, 1908, {.14f, .15f, .18f}); brBox(930, 4, 1880, 1070, 5, 1908, {.6f, .12f, .1f}); brBox(1040, 5, 1884, 1062, 14, 1904, {.9f, .9f, .88f}, BK_CITY);   // navio
    for (int k = 0; k < 8; k++) { brContainer(940 + k * 11.f, 5, 1886, false, TINT[k % 5]); brLootAt(940 + k * 11.f + 4, 5, 1902, .7f); }
    brBox(996, -3, 1810, 1004, brTerrain(1000, 1810) + .2f, 1880, {.5f, .48f, .44f});   // cais ate o navio
    for (int k = 0; k < 12; k++) brBox(1004 + k * .9f, -3, 1876, 1004.9f + k * .9f, 1.9f + k * .27f, 1880, {.5f, .5f, .52f});
}
static void brCondo() {
    const BRGB wall = {.9f, .88f, .82f};
    brFence(1520, 930, 1750, 930, 2.4f, wall, 110); brFence(1520, 1160, 1750, 1160, 2.4f, wall, 110); brFence(1520, 930, 1520, 1160, 2.4f, wall, 105); brFence(1750, 930, 1750, 1160, 2.4f, wall, 110);
    static const BRGB TINT[4] = {{.94f,.9f,.78f},{.86f,.9f,.94f},{.94f,.84f,.76f},{.9f,.92f,.86f}};
    for (int i = 0; i < 6; i++) for (int j = 0; j < 5; j++) {
        const float x = 1532 + i * 36.f, z = 942 + j * 44.f; if (brRoadDist(x + 6, z + 6) < 9) continue;
        if (i == 2 && j == 2) {   // piscina do condominio
            const float y = brTerrain(x + 10, z + 10);
            brDeco(BD_BOX, x - 2, y + .03f, z - 2, 26, .08f, 24, {.85f, .8f, .7f}); brDeco(BD_BOX, x + 1, y + .12f, z + 1, 20, .05f, 18, {.15f, .65f, .85f}); brLootAt(x + 10, y + .2f, z + 10); continue;
        }
        brHouse(x, z, 12, 11, (i + j) % 3 == 0 ? 1 : 2, TINT[(i + j) % 4], true);
        const float y = brTerrain(x + 18, z + 6);
        brDeco(BD_BOX, x + 14, y + .02f, z + 1, 8, .05f, 6, {.2f, .7f, .85f});
        for (int k = 0; k < 5; k++) brDeco(BD_BUSH, x + k * 3.f, brTerrain(x + k * 3.f, z + 16), z + 16, brRange(.6f, 1.1f), 0, 0, {.16f, .45f, .18f});
        if (brRand() < .6f) brCar(x + 17, z + 13, true, {brRange(.1f, .9f), brRange(.1f, .7f), brRange(.1f, .9f)});
        brTree(x + 25, z + 25, brRand() < .5f);
    }
}
static void brFarm() {
    for (int i = 0; i < 4; i++) brHouse(920 + i * 45.f, 240 + (i % 2) * 80.f, 16, 13, 1 + i % 2, {.7f, .25f, .18f}, true);
    for (float x : {970.f, 990.f}) { const float y = brTerrain(x, 345); brBox(x - 3, y - .5f, 342, x + 3, y + 13, 348, {.7f,.72f,.75f}, BK_HIDDEN); brDeco(BD_CYL, x, y, 345, 3.6f, 13, 0, {.72f, .74f, .78f}); brDeco(BD_ROOF, x - 4, y + 13, 341, 8, 3, 8, {.4f, .42f, .45f}); }
    for (int i = 0; i < 26; i++) { const float x = 890 + brRange(0, 240), z = 190 + brRange(0, 220), y = brTerrain(x, z); if (brRoadDist(x, z) < 8) continue; brBox(x, y - .3f, z, x + 1.8f, y + 1.1f, z + 1.8f, {.85f, .72f, .28f}); brLootAt(x + 3, brTerrain(x + 3, z), z, .35f); }
    brFence(880, 180, 1140, 180, 1.0f, {.45f, .32f, .2f}, 110); brFence(880, 420, 1140, 420, 1.0f, {.45f, .32f, .2f}, 130);
}
static void brBuild() {
    if (brBuilt) return;
    brBuilt = true; brSeed = 20261230;
    brH.assign(BR_HN * BR_HN, 0);
    for (int j = 0; j < BR_HN; j++) for (int i = 0; i < BR_HN; i++) brH[j * BR_HN + i] = brShape(i * BR_STEP, j * BR_STEP);
    brCity(); brFavela(); brBase(); brAirport(); brFactory(); brPort(); brCondo(); brFarm();
    for (float z : {450.f, 1000.f, 1450.f}) {   // pontes sobre o rio
        const float cx = brRiverX(z), y = std::max(brTerrain(cx - 36, z), brTerrain(cx + 36, z)) + .2f;
        brBox(cx - 36, y - .6f, z - 6, cx + 36, y, z + 6, {.55f, .53f, .5f});
        for (float s : {-6.f, 5.6f}) brBox(cx - 36, y, z + s, cx + 36, y + 1, z + s + .4f, {.45f, .45f, .47f});
        for (float x = -18; x <= 18; x += 18) brBox(cx + x - 1, -4, z - 5, cx + x + 1, y - .6f, z + 5, {.42f, .41f, .4f});
    }
    for (int i = 0; i < 90; i++) {   // casas soltas pelo mapa
        const float x = brRange(160, BR_WS - 180), z = brRange(160, BR_WS - 180);
        bool free = brRoadDist(x + 5, z + 5) > 11 && std::fabs(x - brRiverX(z)) > 45 && brTerrain(x, z) > 1.5f;
        for (const auto& p : BR_POI) if (std::hypot(x - p.x, z - p.z) < p.r + 60) free = false;
        if (std::hypot(x - 1430, z - 590) < 280) free = false;
        if (free && std::fabs(brTerrain(x + 9, z + 8) - brTerrain(x, z)) < 1.8f) brHouse(x, z, brRange(8, 11), brRange(8, 10), brRand() < .35f ? 2 : 1, {brRange(.55f, .92f), brRange(.45f, .85f), brRange(.35f, .7f)}, true);
    }
    for (int i = 0; i < 5200; i++) {   // matas e pedras
        const float x = brRange(40, BR_WS - 40), z = brRange(40, BR_WS - 40), y = brTerrain(x, z);
        if (y < 1 || brRoadDist(x, z) < 9 || std::fabs(x - brRiverX(z)) < 20) continue;
        bool town = false; for (const auto& p : BR_POI) if (std::hypot(x - p.x, z - p.z) < p.r + 8) town = true;
        if (town || std::hypot(x - 1430, z - 600) < 232) continue;
        if (brBlocked(x, z, y, 3, 2.5f, .1f)) continue;
        if (brNoise(x / 140 + 3, z / 140 + 9) > .5f) brTree(x, z, y < 3.5f);
        else if (brRand() < .07f) { const float s = brRange(.8f, 2.6f); brBox(x - s, y - .6f, z - s, x + s, y + s * .7f, z + s, {.46f, .45f, .42f}, BK_HIDDEN); brDeco(BD_ROCK, x, y, z, s, brRand(), 0, {.48f, .47f, .44f}); }
    }
    for (int i = 0; i < 160; i++) { const float x = brRange(200, BR_WS - 200), z = brRange(200, BR_WS - 200); if (brTerrain(x, z) > 1 && !brBlocked(x, z, brTerrain(x, z), 2, 1)) brLootAt(x, brTerrain(x, z), z); }
}
// ===================== JOGADORES E PARTIDA =====================
enum Mode { M_TRAIN, M_RANKED, M_ROOM, M_ARMS, M_BR };
const int MAXP = 30;
struct Player {
    float x = 0, y = 0, z = 0, yaw = 0, pitch = 0, hp = 100, armor = 150;
    unsigned char active = 0, bot = 0, alive = 0, team = 0, crouch = 0, use = 0, kits = 2;   // use = segurando E
    int weapon = 0, kills = 0, deaths = 0, spawnSeq = 0, breaks = 0;
    int killSeq = 0, killWeapon = 0, money = 800, shotSeq = 0;
    unsigned int profileId = 0;
    char nickname[16] = {};
    unsigned char tag = 0;   // etiqueta (dev / tester)
    unsigned char plates = 3, plating = 0;   // placas guardadas / colocando agora
    unsigned char br = 0;   // battle royale: 0 no aviao, 1 queda livre, 2 paraquedas, 3 no chao
    int weapon2 = -1;                 // arma guardada (-1 = nenhuma)
    unsigned char slot = 0, hold = 0; // tecla 1/2; hold: 0 arma, 1 so as maos, 2+ faca (cor hold-2)
    unsigned char stim = 0, uav = 0, revive = 0, bag = 0;   // equipamentos do battle royale
    int weaponCamo = 0, weaponAtt[NSLOT] = {};
    signed char cosmetics[6] = {-1,-1,-1,-1,-1,-1};
    float sx = 0, sy = 0, sz = 0;   // onde o ultimo tiro chegou
};
struct Match {
    int mode = 0, map = 0, rounds = 6, maxP = 10, score[2] = {0, 0}, round = 1, winner = -1;
    int buy = 0, roundWinner = -1, planted = 0, exploded = 0, defused = 0;
    float bombX = 0, bombZ = 0, bombT = 0, plantT = 0, defuseT = 0;
    float breakTimer = 0, freeze = 0, roundTime = 115;
    unsigned char picks = 0, lossStreak[2] = {0, 0};
    BrState br;
    Player p[MAXP];   // p[] precisa ser o ultimo (a rede envia so os jogadores usados)
} m;
static int me = 0;
static float botCd[MAXP], deadT[MAXP];
static float frand() { return rand() / (float)RAND_MAX; }

// local da bomba: primeira celula livre perto da base azul
static void siteCell(int& cx, int& cz) {
    for (int r = 0; r < MS; r++) for (int j = 6 - r; j <= 6 + r; j++) for (int i = 9 - r; i <= 9 + r; i++)
        if (i > 0 && j > 0 && i < MS - 1 && j < MS - 1 && isFloor(MAPS[mapId][j][i])) { cx = i; cz = j; return; }
    cx = 9; cz = 6;
}
static bool inSite(const Player& p) {
    int i, j; siteCell(i, j);
    return std::hypot(p.x - (i + .5f) * CELL, p.z - (j + .5f) * CELL) < 3.0f;
}
static bool nearBomb(const Player& p) { return std::hypot(p.x - m.bombX, p.z - m.bombZ) < 1.8f; }
static bool canPlant(const Player& p) { return m.buy && !m.planted && p.alive && p.team == 1 && m.freeze <= 0 && m.breakTimer <= 0 && inSite(p); }
static bool canDefuse(const Player& p) { return m.buy && m.planted && p.alive && p.team == 0 && m.breakTimer <= 0 && nearBomb(p); }
static float protT[MAXP], stunT[MAXP], seeT[MAXP];
const int PLATE_MAX = 5;
static const float PLATE_TIME = 1.2f;
static int hurtBy[MAXP];          // quem acertou por ultimo (os bots viram para o atirador)
// memoria de cada bot
struct BotMem {
    int target = -1, ammo = -1, burst = 0, goal = -1, state = 0;
    float velX = 0, velZ = 0, nadeT = 0, seenX = 0, seenZ = 0, memT = 0, lookT = 0, pathT = 0, pathAng = 0, reload = 0, strafeT = 0, strafe = 0, plate = 0, heal = 0, stuckT = 0, lastX = 0, lastZ = 0, crouchT = 0;
};
static BotMem bot[MAXP];
static void addPlate(int id) {
    if (id < 0 || id >= MAXP) return;
    Player& p = m.p[id];
    if (p.alive && p.plates > 0 && p.armor < 150) { p.armor = std::min(150.f, p.armor + 50); p.plates--; }
}
static int plateCap(const Player& p) { return PLATE_MAX + (p.bag ? 4 : 0); }
static void useGear(int id, int what) {
    if (id < 0 || id >= MAXP) return;
    Player& p = m.p[id]; if (!p.alive) return;
    if (what == 1 && p.stim > 0) { p.stim--; p.hp = std::min(100.f, p.hp + 50); }
    else if (what == 2 && p.uav > 0) p.uav--;
}
static int botNade[MAXP];
static void spawn(int id) {
    Player& p = m.p[id];
    if (m.mode == M_BR) {   // comeca dentro do aviao
        protT[id] = 0; botNade[id] = 1; stunT[id] = seeT[id] = 0; hurtBy[id] = -1; bot[id] = BotMem();
        p.br = 0; p.y = BR_ALT; p.pitch = 0; p.weapon2 = -1; p.slot = p.hold = p.stim = p.uav = p.revive = p.bag = 0; p.hp = 100; p.armor = 100; p.plates = 2; p.kits = 1; p.plating = p.crouch = p.use = 0; p.alive = 1; p.spawnSeq++;
        return;
    }
    for (int tries = 0; tries < 500; tries++) {
        float x = (1 + frand() * (MS - 2)) * CELL;
        float z = p.team == 0 ? (1 + frand() * 3) * CELL : (MS - 4 + frand() * 3) * CELL;
        if (groundH(x, z, 0.5f) == 0) { p.x = x; p.z = z; break; }
    }
    protT[id] = 1.5f; botNade[id] = 1; stunT[id] = seeT[id] = 0;
    p.y = 0; p.yaw = p.team ? 3.14159f : 0; p.pitch = 0; p.hp = 100; p.armor = 150; p.plates = 3; p.plating = 0; bot[id] = BotMem(); hurtBy[id] = -1; p.alive = 1; p.crouch = 0; p.use = 0; p.kits = 2; p.spawnSeq++;
}
static void addPlayer(int id, int bot, int team) {
    m.p[id] = Player(); m.p[id].active = 1; m.p[id].bot = bot; m.p[id].team = team;
    m.p[id].weapon = m.buy || m.mode == M_BR ? PISTOL : bot ? rand() % NW : sv.weapon; spawn(id);
}
// Utilitarios do lobby multiplayer: contagem, balanceamento e nomes seguros.
static int activeHumans() {
    int n = 0; for (const Player& p : m.p) if (p.active && !p.bot) ++n; return n;
}
static int activeTeam(int team) {
    int n = 0; for (const Player& p : m.p) if (p.active && p.team == team) ++n; return n;
}
static int balancedTeam(int requested) {
    int a = activeTeam(0), b = activeTeam(1);
    if (a + 1 < b) return 0;
    if (b + 1 < a) return 1;
    return requested == 1 ? 1 : 0;
}
static std::string playerLabel(const Player& p, int id) {
    if (p.nickname[0]) return std::string(p.nickname);
    return p.bot ? "BOT " + std::to_string(id + 1) : "JOGADOR " + std::to_string(id + 1);
}
static double swapAsked = 0;
// duas armas: a nova ocupa o espaco vazio ou o da pistola; senao troca a que esta na mao
static void giveGun(Player& p, int w) {
    if (p.weapon == w) return;
    if (p.weapon2 == w) { std::swap(p.weapon, p.weapon2); p.slot ^= 1; return; }
    if (p.weapon == PISTOL && p.weapon2 < 0) { p.weapon2 = PISTOL; p.weapon = w; p.slot = 0; return; }
    if (p.weapon2 < 0) { p.weapon2 = p.weapon; p.weapon = w; p.slot ^= 1; return; }
    if (p.weapon != PISTOL && p.weapon2 == PISTOL) { std::swap(p.weapon, p.weapon2); p.slot ^= 1; }
    p.weapon = w;
}
static bool tryBuy(int id, int w) {
    if (id < 0 || id >= MAXP || w < 0 || w >= NW) return false;
    Player& p = m.p[id];
    if (!m.buy || m.freeze <= 0 || !p.alive || p.weapon == w || p.weapon2 == w || p.money < PRICE[w]) return false;
    p.money -= PRICE[w]; giveGun(p, w); return true;
}
static void heal(int id) {
    if (id < 0 || id >= MAXP) return;
    Player& p = m.p[id];
    if (p.alive && p.kits > 0 && p.hp < 100) { p.hp = 100; p.kits--; }
}
static void startRound() {
    m.planted = m.exploded = m.defused = 0; m.bombT = m.plantT = m.defuseT = 0;
    m.freeze = 5; m.roundTime = 115; m.roundWinner = -1; m.breakTimer = 0;
    for (int i = 0; i < MAXP; i++) {
        Player& p = m.p[i];
        if (!p.active) continue;
        if (!p.alive) { p.weapon = PISTOL; p.weapon2 = -1; p.slot = 0; }   // quem morreu perde as armas
        spawn(i);
        if (p.bot && p.weapon == PISTOL && p.money >= 2700) {   // compra esperta: fuzil bom quando tem dinheiro
            static const int RIFLE[5] = {23, 9, 0, 24, 11}; for (int t = 0; t < 4; t++) if (tryBuy(i, RIFLE[(i + m.round + t) % 5])) break;
        }
        if (p.bot && p.weapon == PISTOL) for (int t = 0; t < 8; t++) { int w = rand() % (NW - 1); if (w >= PISTOL) w++; if (tryBuy(i, w)) break; }
    }
}
static void brStart();
static void startMatch(int mode) {
    m = Match(); m.mode = mode; m.map = mapId = sv.map; m.rounds = sv.rounds;
    if (mode == M_BR) {
        brBuild(); m.maxP = MAXP; me = 0;
        for (int i = 0; i < m.maxP; i++) addPlayer(i, i != 0, brSquad && i == 0 ? 0 : i);
        if (!brSquad) m.p[0].team = 0;
        brStart(); return;
    }
    m.buy = mode == M_RANKED || mode == M_ROOM;
    m.maxP = mode == M_ARMS ? 12 : mode == M_RANKED ? 8 : mode == M_TRAIN ? optBots + 1 : sv.maxPlayers;
    me = 0; int first = mode == M_ROOM ? sv.roomTeam : 0;
    for (int i = 0; i < m.maxP; i++) addPlayer(i, i != 0, (i + first) % 2);
    if (m.buy) startRound();
}
static bool wallBetween(float ax, float ay, float az, float bx, float by, float bz) {
    if (m.mode == M_BR) return !brSees(ax, ay, az, bx, by, bz);
    float dx = bx - ax, dy = by - ay, dz = bz - az, d = std::sqrt(dx * dx + dy * dy + dz * dz);
    for (float t = 0.3f; t < d; t += 0.3f)
        if (ay + dy * t / d < cellH(ax + dx * t / d, az + dz * t / d)) return true;
    return false;
}
static float calmT[MAXP];
// Somente o anfitriao aplica dano
static void damage(int from, int to, float dmg, int weapon) {
    if (from < 0 || from >= MAXP || to < 0 || to >= MAXP || weapon < 0 || (weapon & 63) > NW + 1) return;
    Player& a = m.p[from]; Player& v = m.p[to];
    if (!v.alive || !a.alive || (a.team == v.team) || m.winner >= 0 || m.breakTimer > 0 || m.freeze > 0) return;
    if (!m.buy && protT[to] > 0) return;
    if (m.mode == M_BR && v.br == 0) return;
    if (m.mode == M_TRAIN && optHeadOnly && from == 0 && !(weapon & WF_HEAD)) return;   // protecao ao renascer
    calmT[to] = 0; hurtBy[to] = from;
    if (v.armor > 0) {
        float soak = std::min(v.armor, dmg); v.armor -= soak; dmg -= soak;
        if (v.armor <= 0) a.breaks++;
    }
    v.hp -= dmg;
    if (v.hp <= 0 && m.mode == M_BR && v.revive) { v.revive = 0; v.hp = 50; protT[to] = 3; return; }   // auto-reanimacao
    if (v.hp <= 0) {
        v.hp = 0; v.alive = 0; v.deaths++; deadT[to] = 0; a.kills++; a.killSeq++; a.killWeapon = weapon; if (a.plates < PLATE_MAX) a.plates++; v.plating = 0;
        const int base = weapon & 63;   // premio depende da arma
        const int prize = base == NW + 1 ? 1500 : (base == 2 || base == 16 || base == 25) ? 900 : (base == 3 || base == 21) ? 150 : (base == 1 || (base >= 6 && base <= 8) || base == 14 || base == 19 || base == 22) ? 600 : 300;
        a.money = std::min(16000, a.money + prize);
        if (m.mode == M_ARMS) m.score[a.team]++;
    }
}
// Tiro: devolve o alvo atingido (ou -1); atravessa uma caixa com armas fortes
static int raycast(int shooter, float ox, float oy, float oz, float dx, float dy, float dz, float range, bool& head, bool pierce, float& mult, float& dist) {
    bool through = false; mult = 1; head = false; dist = range;
    if (m.mode == M_BR) {   // mundo grande: teste exato contra cada jogador
        float best = brRay(ox, oy, oz, dx, dy, dz, range); int hit = -1;
        for (int i = 0; i < MAXP; i++) {
            const Player& p = m.p[i];
            if (i == shooter || !p.alive || !p.active || p.br == 0) continue;
            const float l = dx * dx + dz * dz; if (l < 1e-6f) continue;
            const float t = ((p.x - ox) * dx + (p.z - oz) * dz) / l; if (t < .2f || t > best) continue;
            const float ex = ox + dx * t - p.x, ez = oz + dz * t - p.z, y = oy + dy * t, h = p.crouch ? 1.2f : 1.8f;
            if (ex * ex + ez * ez < .22f && y > p.y && y < p.y + h) { best = t; hit = i; head = y > p.y + h - .35f; mult = y < p.y + h * .42f ? .75f : 1.f; }
        }
        if (hit >= 0) { dist = best; mult *= 1 - .35f * std::max(0.f, std::min(1.f, (best - range * .4f) / (range * .6f))); }
        return hit;
    }
    for (float t = 0.2f; t < range; t += 0.15f) {
        float x = ox + dx * t, y = oy + dy * t, z = oz + dz * t;
        const float ch = cellH(x, z);
        if (y < 0) return -1;
        if (y < ch) { if (pierce && ch < 2) through = true; else return -1; }
        for (int i = 0; i < MAXP; i++) {
            const Player& p = m.p[i];
            if (i == shooter || !p.alive || !p.active) continue;
            float h = p.crouch ? 1.2f : 1.8f, ex = x - p.x, ez = z - p.z;
            if (ex * ex + ez * ez < 0.2f && y > p.y && y < p.y + h) {
                head = y > p.y + h - 0.35f; dist = t;
                if (y < p.y + h * .42f) mult *= .75f;                                   // perna
                if (through) mult *= .5f;
                mult *= 1 - .35f * std::max(0.f, std::min(1.f, (t - range * .4f) / (range * .6f)));   // queda com a distancia
                return i;
            }
        }
    }
    return -1;
}
static float shotAge[MAXP];
static void fireShot(int id, float x, float y, float z) {
    Player& p = m.p[id]; p.sx = x; p.sy = y; p.sz = z; p.shotSeq++; shotAge[id] = 3;
}
static bool smoked(float ax, float ay, float az, float bx, float by, float bz);
static void throwNade(int owner, int kind, float x, float y, float z, float vx, float vy, float vz);
// direcao do proximo passo ate o inimigo mais proximo (busca em largura no mapa)
static float pathYaw(const Player& b, int goal = -1) {
    auto cell = [](float v) { return std::max(0, std::min(MS - 1, (int)(v / CELL))); };
    int from[MS * MS], queue[MS * MS], head = 0, tail = 0;
    std::fill(from, from + MS * MS, -1);
    int start = cell(b.z) * MS + cell(b.x); from[start] = start; queue[tail++] = start;
    while (head < tail) {
        int c = queue[head++], x = c % MS, z = c / MS;
        bool enemy = false;
        for (const auto& o : m.p) if (o.active && o.alive && o.team != b.team && cell(o.x) == x && cell(o.z) == z) enemy = true;
        if (goal >= 0) enemy = c == goal;
        if (enemy && c != start) {
            while (from[c] != start) c = from[c];
            return std::atan2((c % MS + .5f) * CELL - b.x, (c / MS + .5f) * CELL - b.z);
        }
        const int nx[4] = {x + 1, x - 1, x, x}, nz[4] = {z, z, z + 1, z - 1};
        for (int i = 0; i < 4; i++) {
            if (nx[i] < 0 || nz[i] < 0 || nx[i] >= MS || nz[i] >= MS || !isFloor(MAPS[mapId][nz[i]][nx[i]])) continue;
            int n = nz[i] * MS + nx[i];
            if (from[n] < 0) { from[n] = c; queue[tail++] = n; }
        }
    }
    return b.yaw;
}
static bool walkable(int x, int z) { return x >= 0 && z >= 0 && x < MS && z < MS && isFloor(MAPS[mapId][z][x]); }
static int cellOf(float x, float z) { return std::max(0, std::min(MS - 1, (int)(z / CELL))) * MS + std::max(0, std::min(MS - 1, (int)(x / CELL))); }
static float wrapAng(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }
// escolhe um lugar para patrulhar perto de (x, z)
static int patrolCell(float x, float z, int radius) {
    const int cx = (int)(x / CELL), cz = (int)(z / CELL);
    for (int t = 0; t < 30; t++) {
        const int nx = cx + rand() % (radius * 2 + 1) - radius, nz = cz + rand() % (radius * 2 + 1) - radius;
        if (walkable(nx, nz) && (nx != cx || nz != cz)) return nz * MS + nx;
    }
    return -1;
}
// procura um lugar perto que o inimigo nao enxerga
static int coverCell(const Player& b, float ex, float ez) {
    const int cx = (int)(b.x / CELL), cz = (int)(b.z / CELL); int best = -1; float bd = 1e9f;
    for (int dz = -4; dz <= 4; dz++) for (int dx = -4; dx <= 4; dx++) {
        const int nx = cx + dx, nz = cz + dz; if (!walkable(nx, nz)) continue;
        const float x = (nx + .5f) * CELL, z = (nz + .5f) * CELL;
        const float d = std::hypot(x - b.x, z - b.z) - std::hypot(x - ex, z - ez) * .3f;
        if (d < bd && wallBetween(ex, 1.6f, ez, x, 1.2f, z)) { bd = d; best = nz * MS + nx; }
    }
    return best;
}
static void brBots(float dt);
static void brRules(float dt);
static void updateBots(float dt) {
    if (m.mode == M_BR) { brBots(dt); return; }
    if (m.freeze > 0 || m.breakTimer > 0 || m.winner >= 0) return;
    static unsigned int tick = 0; tick++;
    const int diff = std::max(0, std::min(3, cfg.difficulty));
    static const float REACT[4] = {.65f, .4f, .24f, .12f}, AIM[4] = {.55f, 1.f, 1.3f, 1.6f}, TURN[4] = {4.f, 6.f, 9.f, 13.f}, FOV[4] = {.25f, 0.f, -.2f, -.35f};
    for (int i = 0; i < MAXP; i++) {
        Player& b = m.p[i];
        if (!b.active || !b.bot || !b.alive) continue;
        BotMem& me_ = bot[i];
        const Weapon& w = WEAPONS[b.weapon];
        const int cat = CAT_OF[b.weapon];
        if (me_.ammo < 0) { me_.ammo = w.mag; me_.lastX = b.x; me_.lastZ = b.z; }
        b.use = 0; b.crouch = 0; b.plating = 0;
        if (stunT[i] > 0) { stunT[i] -= dt; b.yaw = wrapAng(b.yaw + dt * 3); me_.target = -1; continue; }   // cego pela granada de luz
        // ---- enxergar (algumas vezes por segundo, cada bot numa hora diferente: mais leve)
        if ((tick + i) % 4 == 0 || (me_.target >= 0 && !m.p[me_.target].alive)) {
            int best = -1; float bd = 1e9f;
            const float fx = std::sin(b.yaw), fz = std::cos(b.yaw);
            for (int j = 0; j < MAXP; j++) {
                const Player& o = m.p[j];
                if (!o.alive || !o.active || o.team == b.team) continue;
                const float dx = o.x - b.x, dz = o.z - b.z, d = std::hypot(dx, dz);
                const bool noticed = j == me_.target || d < 5 || (dx * fx + dz * fz) > d * FOV[diff] || (shotAge[j] > 0 && d < 30) || (hurtBy[i] == j && calmT[i] < 1.5f);
                const float score = d * (j == me_.target ? .7f : 1.f) * (diff >= 2 ? .7f + o.hp / 300.f : 1.f);   // foca quem esta fraco
                if (noticed && score < bd && !wallBetween(b.x, b.y + 1.6f, b.z, o.x, o.y + 1.2f, o.z) && !smoked(b.x, b.y + 1.6f, b.z, o.x, o.y + 1.2f, o.z)) { bd = score; best = j; }
            }
            if (best != me_.target && best >= 0 && me_.memT <= 0) seeT[i] = 0;
            me_.target = best;
            if (best >= 0 && diff > 0) for (int j = 0; j < MAXP; j++) {   // avisa os colegas perto
                const Player& o = m.p[j];
                if (j != i && o.active && o.alive && o.bot && o.team == b.team && bot[j].target < 0 && bot[j].memT <= 0 && std::hypot(o.x - b.x, o.z - b.z) < 18) {
                    bot[j].seenX = m.p[best].x; bot[j].seenZ = m.p[best].z; bot[j].memT = 4;
                }
            }
        }
        const int target = me_.target;
        float dist = 1e9f, want = b.yaw, fwd = 0, side = 0, moveAng = b.yaw;
        if (target >= 0) {
            const Player& o = m.p[target];
            dist = std::hypot(o.x - b.x, o.z - b.z);
            if (me_.memT > 5.8f && dt > 0) { me_.velX = std::max(-6.f, std::min(6.f, (o.x - me_.seenX) / dt)); me_.velZ = std::max(-6.f, std::min(6.f, (o.z - me_.seenZ) / dt)); }
            me_.seenX = o.x; me_.seenZ = o.z; me_.memT = 6; seeT[i] += dt; me_.goal = -1;
            want = std::atan2(o.x - b.x, o.z - b.z);
        } else {
            seeT[i] = std::max(0.f, seeT[i] - dt); me_.memT -= dt;
            // ouviu tiro ou levou tiro sem ver quem foi: vira para la
            const int h = hurtBy[i];
            if (h >= 0 && calmT[i] < 1.f && m.p[h].alive) { me_.seenX = m.p[h].x; me_.seenZ = m.p[h].z; me_.memT = 5; }
            else if (me_.memT <= 0) for (int j = 0; j < MAXP; j++)
                if (m.p[j].alive && m.p[j].team != b.team && shotAge[j] > 2 && std::hypot(m.p[j].x - b.x, m.p[j].z - b.z) < 28) { me_.seenX = m.p[j].x; me_.seenZ = m.p[j].z; me_.memT = 5; }
        }
        // perdeu de vista: imagina para onde o inimigo correu e usa granada no esconderijo
        me_.nadeT -= dt;
        if (target < 0 && me_.memT > 0) {
            if (me_.memT > 5.2f && diff >= 2) { const float px = me_.seenX + me_.velX * dt, pz = me_.seenZ + me_.velZ * dt; if (cellH(px, pz) == 0) { me_.seenX = px; me_.seenZ = pz; } }
            const float d = std::hypot(me_.seenX - b.x, me_.seenZ - b.z);
            if (diff >= 1 && botNade[i] > 0 && me_.nadeT <= 0 && me_.memT > 3 && d > 7 && d < 18 && frand() < dt * .25f * diff) {
                const float a = std::atan2(me_.seenX - b.x, me_.seenZ - b.z); b.yaw = a; botNade[i]--; me_.nadeT = 8;
                throwNade(i, diff >= 2 && rand() % 2 ? 2 : 0, b.x, b.y + 1.6f, b.z, std::sin(a) * d * .62f, 6.f, std::cos(a) * d * .62f);
            }
        }
        // ---- recarregar
        if (me_.reload > 0) { if ((me_.reload -= dt) <= 0) me_.ammo = w.mag; }
        else if (me_.ammo <= 0 || (target < 0 && me_.ammo < w.mag / 3)) me_.reload = 1.8f;
        // ---- atirar em rajadas, so quando a mira chegou no alvo
        botCd[i] -= dt;
        if (target >= 0 && me_.plate <= 0 && me_.reload <= 0) {
            const Player& o = m.p[target];
            if (botNade[i] > 0 && dist > 9 && dist < 20 && seeT[i] > .5f && frand() < dt * .12f) {   // granada
                botNade[i]--; throwNade(i, 0, b.x, b.y + 1.6f, b.z, std::sin(b.yaw) * dist * .62f, 5.5f, std::cos(b.yaw) * dist * .62f);
            }
            if (botCd[i] <= 0 && dist < w.range && seeT[i] > REACT[diff] && std::fabs(wrapAng(want - b.yaw)) < .2f) {
                const bool slow = w.delay >= .35f || w.pellets > 1;
                if (me_.burst <= 0) me_.burst = slow ? 1 : 2 + rand() % (cat == 6 ? 2 : cat == 5 ? 6 : 4);
                me_.burst--; me_.ammo--;
                botCd[i] = me_.burst > 0 ? std::max(.09f, w.delay * 1.2f) : (slow ? w.delay + .3f : .32f) + frand() * .35f;
                float chance = AIM[diff] * (m.mode == M_TRAIN ? .5f : 1.f) * (slow ? .42f : .2f) * std::max(.2f, 1 - dist / 60);
                if (seeT[i] > 1.4f && diff >= 2) chance *= 1.2f;   // ajusta a mira quanto mais tempo ve voce
                if (std::hypot(o.x - me_.lastX, o.z - me_.lastZ) > 0 && (o.y > .1f || o.crouch)) chance *= .85f;
                const bool hit = frand() < chance;
                const float miss = hit ? 0.f : 1.5f;
                const float ex = o.x + (frand() - .5f) * miss, ey = o.y + (o.crouch ? .8f : 1.3f) + (frand() - .3f) * miss * .6f, ez = o.z + (frand() - .5f) * miss;
                fireShot(i, ex, ey, ez);
                const bool head = hit && frand() < .03f + .03f * diff;
                if (hit) damage(i, target, w.dmg * (w.pellets > 1 ? 4 : 1) * (head ? 1.6f : 1.f), head ? b.weapon | WF_HEAD : b.weapon);
            }
        }
        // ---- colete e kit medico: se protege antes
        const bool lowArmor = b.armor <= 50 && b.plates > 0, weak = b.hp < 40 || b.armor <= 0;
        const bool safe = target < 0 && calmT[i] > 1.2f;
        if (me_.plate > 0) {
            if (target >= 0 && dist < 7) me_.plate = 0;   // inimigo em cima: larga a placa e atira
            else { b.plating = 1; if ((me_.plate -= dt) <= 0) addPlate(i); }
        } else if (safe && b.plates > 0 && b.armor <= 100) me_.plate = PLATE_TIME;
        if (safe && b.hp < 60 && b.kits > 0 && me_.plate <= 0) { if ((me_.heal += dt) > 2.5f) { heal(i); me_.heal = 0; } } else me_.heal = 0;
        // ---- andar
        me_.pathT -= dt;
        auto goTo = [&](int goal) {   // caminho recalculado algumas vezes por segundo
            if (goal < 0) return false;
            if (goal == cellOf(b.x, b.z)) return false;
            if (me_.pathT <= 0 || me_.goal != goal) { me_.goal = goal; me_.pathT = .2f; me_.pathAng = pathYaw(b, goal); }
            moveAng = me_.pathAng; return true;
        };
        const float speedRun = 3.6f, speedWalk = 2.6f;
        if (target >= 0) {
            if ((lowArmor || weak) && diff > 0) {   // ferido: procura cobertura
                if (me_.state != 1 || me_.pathT <= -1) { me_.state = 1; me_.goal = coverCell(b, m.p[target].x, m.p[target].z); me_.pathT = 0; }
                if (goTo(me_.goal)) fwd = speedRun; else fwd = -2.4f;
                side = me_.goal < 0 ? me_.strafe : 0;
            } else {
                me_.state = 0;
                const float keep = w.pellets > 1 ? 4.f : cat == 2 ? 8.f : cat == 4 ? 22.f : 13.f;
                if (dist > keep + 3) { fwd = speedWalk; moveAng = want; } else if (dist < keep * .5f) { fwd = -speedWalk * .8f; moveAng = want; }
                side = me_.strafe;
                if (cat == 4 && me_.burst == 0 && botCd[i] < .25f) { side = 0; fwd = 0; }   // sniper para antes de atirar
                if (me_.crouchT > 0 && diff >= 2) { b.crouch = 1; side = 0; fwd = 0; }
            }
            if ((me_.strafeT -= dt) <= 0) {
                me_.strafeT = .4f + frand() * .9f;
                me_.strafe = (frand() < .5f ? -1.f : 1.f) * (diff ? 1.5f + frand() : .8f);
                me_.crouchT = frand() < .2f ? me_.strafeT : 0;
            }
            me_.crouchT -= dt;
        } else {
            int goal = -1; bool objective = false;
            if (m.buy && m.planted) { goal = cellOf(m.bombX, m.bombZ); objective = true; }
            else if (m.buy && b.team == 1) {   // atacantes se dividem: meio, esquerda e direita
                int cx, cz; siteCell(cx, cz); const int lane = i % 6 < 2 ? 0 : i % 6 < 4 ? -6 : 6;
                if (diff >= 1 && lane && b.z / CELL > cz + 4) { const int lx = std::max(1, std::min(MS - 2, cx + lane)); for (int r = 0; r < 4 && goal < 0; r++) for (int dx = -r; dx <= r; dx++) if (walkable(lx + dx, cz + 3)) { goal = (cz + 3) * MS + lx + dx; break; } }
                if (goal < 0) goal = cz * MS + cx;
                objective = true;
            } else if (m.buy && b.team == 0 && diff >= 1 && me_.memT <= 0) {   // defensores guardam angulos da bomba
                int cx, cz; siteCell(cx, cz); static const int AX[4] = {-4, 4, -2, 3}, AZ[4] = {1, 1, -2, -1}; const int k = (i / 2) % 4;
                for (int r = 0; r < 4 && goal < 0; r++) for (int dx = -r; dx <= r; dx++) if (walkable(cx + AX[k] + dx, cz + AZ[k])) { goal = (cz + AZ[k]) * MS + cx + AX[k] + dx; break; }
                if (goal >= 0) { objective = true; if (goal == cellOf(b.x, b.z)) { want = std::sin(m.roundTime * .7f + i) * .9f; b.crouch = diff >= 2 && (i + m.round) % 3 == 0; } }
            }
            if (canPlant(b) || canDefuse(b)) { b.use = 1; me_.plate = 0; b.plating = 0; }
            else if (m.planted && nearBomb(b)) { want = wrapAng(b.yaw + dt * .9f); }   // guardando a bomba, olhando em volta
            else {
                if (me_.state == 1 && me_.plate > 0) goal = me_.goal;                 // fica na cobertura
                else if (me_.memT > 0) { goal = cellOf(me_.seenX, me_.seenZ); if (goal == cellOf(b.x, b.z)) me_.memT = 0; }   // vai ate onde viu
                else if (!objective) {   // patrulha
                    if (me_.state != 2 || me_.goal < 0 || me_.goal == cellOf(b.x, b.z)) {
                        if (me_.lookT > 0) { me_.lookT -= dt; want = wrapAng(b.yaw + std::sin(me_.lookT * 3 + i) * dt * 2.5f); }
                        else {
                            const float mid = MS * CELL / 2;
                            goal = patrolCell(frand() < .5f ? mid : b.x, frand() < .5f ? mid : b.z, 5);
                            me_.state = 2; me_.lookT = 1.2f;
                        }
                    } else goal = me_.goal;
                }
                if (goTo(goal)) { fwd = me_.plate > 0 ? 1.8f : (objective || me_.memT > 0) ? speedRun : speedWalk; want = moveAng; }
                else if (me_.memT > 0) want = std::atan2(me_.seenX - b.x, me_.seenZ - b.z);
            }
        }
        // vira suave (mais rapido nas dificuldades altas)
        const float turn = TURN[diff] * dt, diffAng = wrapAng(want - b.yaw);
        b.yaw = wrapAng(b.yaw + std::max(-turn, std::min(turn, diffAng)));
        const float nx = b.x + (std::sin(moveAng) * fwd - std::cos(b.yaw) * side) * dt, nz = b.z + (std::cos(moveAng) * fwd + std::sin(b.yaw) * side) * dt;
        if (groundH(nx, b.z, 0.35f) == 0) b.x = nx;
        if (groundH(b.x, nz, 0.35f) == 0) b.z = nz;
        // ---- preso numa quina: muda de ideia
        if ((me_.stuckT += dt) > 1.f) {
            if ((std::fabs(fwd) + std::fabs(side)) > 1 && std::hypot(b.x - me_.lastX, b.z - me_.lastZ) < .35f) { me_.strafe = -me_.strafe; me_.goal = -1; me_.state = 0; me_.memT = 0; me_.pathT = 0; }
            me_.stuckT = 0; me_.lastX = b.x; me_.lastZ = b.z;
        }
    }
}
// ===================== BATTLE ROYALE: PARTIDA, ZONA, LOOT E BOTS =====================
static int brGun = -1;                  // arma principal que voce pegou no chao
static int brNear = -1, brPlace = 0;    // loot ao alcance e sua colocacao final
static bool isBR() { return m.mode == M_BR; }
static void brPlanePos(float t, float& x, float& z, float& yaw) {
    const float a = m.br.planeAng, s = -1100 + BR_AIRSPEED * std::max(0.f, t - BR_INTRO);
    x = 1000 + std::sin(a) * s; z = 1000 + std::cos(a) * s; yaw = a;
}
static float brPlaneAlong(float t) { return -1100 + BR_AIRSPEED * std::max(0.f, t - BR_INTRO); }
static bool brOverIsland(float x, float z) { return x > 90 && z > 90 && x < BR_WS - 90 && z < BR_WS - 90; }
static float brRangeOf(int w) { return std::min(300.f, WEAPONS[w].range * 2.2f); }
static bool brTaken(int i) { return m.br.looted[i >> 3] >> (i & 7) & 1; }
static bool brTake(int id, int i) {   // so o anfitriao decide
    if (id < 0 || id >= MAXP || i < 0 || i >= (int)brLoot.size() || brTaken(i)) return false;
    Player& p = m.p[id]; const BLoot& l = brLoot[i];
    if (!p.alive || std::hypot(p.x - l.x, p.z - l.z) > 4.f || std::fabs(p.y - l.y) > 2.5f) return false;
    if (l.type == BL_PLATE) { if (p.plates >= plateCap(p)) return false; p.plates = (unsigned char)std::min(plateCap(p), p.plates + 2); }
    else if (l.type == BL_KIT) { if (p.kits >= 5) return false; p.kits++; }
    else if (l.type == BL_GUN && p.bot) p.weapon = l.weapon;
    else if (l.type == BL_STIM) { if (p.stim >= 3) return false; p.stim++; }
    else if (l.type == BL_REVIVE) { if (p.revive) return false; p.revive = 1; }
    else if (l.type == BL_UAV) { if (p.uav >= 2) return false; p.uav++; }
    else if (l.type == BL_BAG) { if (p.bag) return false; p.bag = 1; }
    m.br.looted[i >> 3] |= (unsigned char)(1 << (i & 7));
    return true;
}
static int brNearestLoot(float x, float y, float z, float range, int type) {
    int best = -1; float bd = range;
    for (size_t i = 0; i < brLoot.size(); i++) {
        const BLoot& l = brLoot[i]; if ((type >= 0 && l.type != type) || (std::fabs(l.y - y) > 2.f && std::fabs(l.y - brTerrain(l.x, l.z)) > 1.f) || brTaken((int)i)) continue;
        const float d = std::hypot(l.x - x, l.z - z); if (d < bd) { bd = d; best = (int)i; }
    }
    return best;
}

struct BrBot { float dropX = 1000, dropZ = 1000, seenX = 0, seenZ = 0, memT = 0, seeT = 0, reload = 0, plate = 0, heal = 0, strafeT = 0, strafe = 1, stuckT = 0, lx = 0, lz = 0,
    avoidT = 0, avoidA = 0, vy = 0, landT = 0, coverT = 0, coverX = 0, coverZ = 0, goX = 0, goZ = 0, lootT = 0, evadeT = 0; int target = -1, ammo = 30, burst = 0, loot = -1; };
static BrBot brBot[MAXP];
static void brPickZone() {   // proximo circulo, sempre dentro do atual e de preferencia em terra firme
    static const float R[7] = {1450, 620, 340, 180, 85, 32, 1};
    m.br.nr = R[std::min(6, m.br.stage + 1)];
    for (int t = 0; t < 40; t++) {
        const float a = frand() * 6.283f, d = std::sqrt(frand()) * std::max(0.f, m.br.r - m.br.nr) * .8f;
        m.br.ncx = std::max(220.f, std::min(BR_WS - 220, m.br.cx + std::cos(a) * d)); m.br.ncz = std::max(220.f, std::min(BR_WS - 220, m.br.cz + std::sin(a) * d));
        if (brTerrain(m.br.ncx, m.br.ncz) > 1.5f) break;
    }
}
static void brStart() {
    m.br = BrState(); m.br.planeAng = frand() * 6.2831853f; m.br.cx = m.br.cz = 1000; m.br.r = 1450; m.br.stage = 0; m.br.phaseT = 75;
    brPickZone(); brGun = -1; brNear = -1; brPlace = 0;
    const float dx = std::sin(m.br.planeAng), dz = std::cos(m.br.planeAng);
    for (int i = 0; i < MAXP; i++) {
        Player& p = m.p[i]; brBot[i] = BrBot();
        if (!p.active) continue;
        p.br = 0; p.y = BR_ALT; brPlanePos(0, p.x, p.z, p.yaw);
        // cada bot escolhe uma cidade perto da rota do aviao
        for (int t = 0; t < 12; t++) {
            const BPoi& q = BR_POI[rand() % BR_NPOI];
            brBot[i].dropX = q.x + (frand() - .5f) * q.r * 1.6f; brBot[i].dropZ = q.z + (frand() - .5f) * q.r * 1.6f;
            if (std::fabs((brBot[i].dropX - 1000) * dz - (brBot[i].dropZ - 1000) * dx) < 420) break;
        }
        {   // mira numa arma que esta no chao a ceu aberto perto de onde quer cair
            int best = -1; float bd = 160;
            for (size_t k = 0; k < brLoot.size(); k++) {
                const BLoot& l = brLoot[k]; if (l.type != BL_GUN || std::fabs(l.y - brTerrain(l.x, l.z)) > 1.f) continue;
                const float d = std::hypot(l.x - brBot[i].dropX, l.z - brBot[i].dropZ);
                if (d < bd && brSees(l.x, l.y + 1.f, l.z, l.x, l.y + 40.f, l.z)) { bd = d; best = (int)k; }
            }
            if (best >= 0) { brBot[i].dropX = brLoot[best].x + (frand() - .5f); brBot[i].dropZ = brLoot[best].z + (frand() - .5f); }
        }
        brBot[i].ammo = WEAPONS[PISTOL].mag;
    }
}
static bool brHumanAlive() { for (const auto& p : m.p) if (p.active && !p.bot && p.alive) return true; return false; }
static int brAliveTeams(int* count = nullptr) {
    bool seen[256] = {}; int teams = 0, n = 0;
    for (const auto& p : m.p) if (p.active && p.alive) { n++; if (!seen[p.team]) { seen[p.team] = true; teams++; } }
    if (count) *count = n;
    return teams;
}
static void brRules(float dt) {
    static const float WAIT[6] = {75, 45, 40, 30, 25, 20}, SHRINK[6] = {50, 40, 35, 30, 25, 25}, DPS[7] = {1.5f, 3, 5, 8, 11, 15, 20};
    if (m.br.wait > 0) { m.br.wait -= dt; return; }
    m.br.t += dt;
    for (int i = 0; i < MAXP; i++) { protT[i] -= dt; shotAge[i] -= dt; calmT[i] += dt; }
    if (m.winner >= 0 || m.br.t < BR_INTRO) return;
    if (m.br.stage < 6) {
        m.br.phaseT -= dt;
        if (m.br.shrinking) {
            const float k = 1 - std::max(0.f, m.br.phaseT) / SHRINK[m.br.stage];
            m.br.cx = m.br.ox + (m.br.ncx - m.br.ox) * k; m.br.cz = m.br.oz + (m.br.ncz - m.br.oz) * k; m.br.r = m.br.orad + (m.br.nr - m.br.orad) * k;
        }
        if (m.br.phaseT <= 0) {
            if (!m.br.shrinking) { m.br.shrinking = 1; m.br.phaseT = SHRINK[m.br.stage]; m.br.ox = m.br.cx; m.br.oz = m.br.cz; m.br.orad = m.br.r; }
            else { m.br.shrinking = 0; m.br.cx = m.br.ncx; m.br.cz = m.br.ncz; m.br.r = m.br.nr; m.br.stage++; if (m.br.stage < 6) { m.br.phaseT = WAIT[m.br.stage]; brPickZone(); } }
        }
    }
    for (int i = 0; i < MAXP; i++) {
        Player& p = m.p[i]; if (!p.active) continue;
        if (!p.alive) { deadT[i] += dt; continue; }
        if (p.br < 3) continue;
        if (std::hypot(p.x - m.br.cx, p.z - m.br.cz) > m.br.r) {   // fora da zona: o gas tira vida
            p.hp -= DPS[std::min(6, (int)m.br.stage)] * dt;
            if (p.hp <= 0) { p.hp = 0; p.alive = 0; p.deaths++; deadT[i] = 0; }
        } else if (calmT[i] > 7 && p.hp < 100) p.hp = std::min(100.f, p.hp + 10 * dt);
    }
    if (m.br.t > BR_INTRO + 4) {
        const int teams = brAliveTeams();
        if (teams <= 1 || !brHumanAlive()) {
            int best = -1;
            for (int i = 0; i < MAXP; i++) if (m.p[i].active && m.p[i].alive && (best < 0 || m.p[i].kills > m.p[best].kills)) best = i;
            m.winner = 100 + (best >= 0 ? m.p[best].team : 99);
        }
    }
}
static void brBots(float dt) {
    if (m.winner >= 0 || m.br.t < BR_INTRO) {
        if (m.br.t < BR_INTRO) for (int i = 0; i < MAXP; i++) if (m.p[i].bot && m.p[i].active) brPlanePos(m.br.t, m.p[i].x, m.p[i].z, m.p[i].yaw);
        return;
    }
    static unsigned int tick = 0; tick++;
    const int diff = std::max(0, std::min(3, cfg.difficulty));
    static const float REACT[4] = {.9f, .6f, .4f, .25f}, AIM[4] = {.5f, .85f, 1.15f, 1.45f}, TURN[4] = {4.f, 6.f, 9.f, 13.f}, SIGHT[4] = {80, 110, 140, 175};
    float px, pz, pyaw; brPlanePos(m.br.t, px, pz, pyaw);
    for (int i = 0; i < MAXP; i++) {
        Player& b = m.p[i];
        if (!b.active || !b.bot || !b.alive) continue;
        BrBot& me_ = brBot[i];
        b.use = 0; b.crouch = 0; b.plating = 0;
        if (b.br == 0) {   // no aviao: pula quando passa perto de onde quer cair
            b.x = px; b.z = pz; b.y = BR_ALT; b.yaw = pyaw;
            const float along = brPlaneAlong(m.br.t), want = (me_.dropX - 1000) * std::sin(pyaw) + (me_.dropZ - 1000) * std::cos(pyaw) - 60 - i % 7 * 9.f;
            if ((brOverIsland(px, pz) && along >= want) || (along > 200 && !brOverIsland(px, pz))) { b.br = 1; b.y = BR_ALT - 5; b.x += (frand() - .5f) * 8; b.z += (frand() - .5f) * 8; }
            continue;
        }
        if (b.br < 3) {
            const float h = b.y - brTerrain(b.x, b.z), dx = me_.dropX - b.x, dz = me_.dropZ - b.z, d = std::hypot(dx, dz);
            if (b.br == 1 && h < 95) b.br = 2;
            const float sp = b.br == 1 ? 34.f : 17.f, fall = b.br == 1 ? 46.f : 9.5f;
            if (d > 2) { b.yaw = std::atan2(dx, dz); const float nx = b.x + dx / d * sp * dt, nz = b.z + dz / d * sp * dt; if (!brBlocked(nx, nz, b.y, 1.8f, .4f)) { b.x = nx; b.z = nz; } }
            const float floor = brFloor(b.x, b.z, b.y, .35f);
            b.y -= fall * dt;
            if (b.y <= floor) { b.y = floor; b.br = 3; me_.landT = m.br.t; me_.goX = b.x; me_.goZ = b.z; me_.lx = b.x; me_.lz = b.z; }
            continue;
        }
        const Weapon& w = WEAPONS[b.weapon]; const int cat = CAT_OF[b.weapon];
        if (stunT[i] > 0) { stunT[i] -= dt; b.yaw = wrapAng(b.yaw + dt * 3); continue; }
        // ---- enxergar e ouvir
        if ((tick + i) % 5 == 0 || (me_.target >= 0 && !m.p[me_.target].alive)) {
            int best = -1; float bd = 1e9f; const float fx = std::sin(b.yaw), fz = std::cos(b.yaw);
            for (int j = 0; j < MAXP; j++) {
                const Player& o = m.p[j];
                if (!o.alive || !o.active || o.team == b.team || o.br == 0) continue;
                const float dx = o.x - b.x, dz = o.z - b.z, d = std::hypot(dx, dz);
                if (d > (o.br == 3 ? SIGHT[diff] : 60.f) || (o.crouch && d > SIGHT[diff] * .55f && j != me_.target)) continue;
                const bool noticed = j == me_.target || d < 9 || (dx * fx + dz * fz) > d * (diff >= 2 ? -.15f : .2f) || (shotAge[j] > 0 && d < 70) || (hurtBy[i] == j && calmT[i] < 2.f);
                const float score = d * (j == me_.target ? .65f : 1.f) * (hurtBy[i] == j ? .7f : 1.f);
                if (noticed && score < bd && brSees(b.x, b.y + 1.6f, b.z, o.x, o.y + 1.2f, o.z) && !smoked(b.x, b.y + 1.6f, b.z, o.x, o.y + 1.2f, o.z)) { bd = score; best = j; }
            }
            if (best != me_.target && best >= 0 && me_.memT <= 0) me_.seeT = 0;
            me_.target = best;
            if (best < 0) for (int j = 0; j < MAXP; j++) if (j != i && m.p[j].alive && m.p[j].team != b.team && shotAge[j] > 2 && std::hypot(m.p[j].x - b.x, m.p[j].z - b.z) < 120 && me_.memT <= 0) { me_.seenX = m.p[j].x; me_.seenZ = m.p[j].z; me_.memT = 7; }
        }
        const int target = me_.target;
        float dist = 1e9f, want = b.yaw, goX = me_.goX, goZ = me_.goZ, speed = 0, side = 0;
        const float zoneD = std::hypot(b.x - m.br.cx, b.z - m.br.cz), nextD = std::hypot(b.x - m.br.ncx, b.z - m.br.ncz);
        const bool mustMove = zoneD > m.br.r - 6 || (nextD > m.br.nr && (m.br.shrinking || m.br.phaseT < 25));
        const bool hurt = b.hp < 50 || b.armor <= 0;
        if (target >= 0) {
            const Player& o = m.p[target];
            dist = std::hypot(o.x - b.x, o.z - b.z); me_.seenX = o.x; me_.seenZ = o.z; me_.memT = 8; me_.seeT += dt;
            want = std::atan2(o.x - b.x, o.z - b.z);
        } else { me_.seeT = std::max(0.f, me_.seeT - dt); me_.memT -= dt; if (hurtBy[i] >= 0 && calmT[i] < 1.f && m.p[hurtBy[i]].alive) { me_.seenX = m.p[hurtBy[i]].x; me_.seenZ = m.p[hurtBy[i]].z; me_.memT = 6; } }
        // ---- recarregar e atirar em rajadas
        if (me_.reload > 0) { if ((me_.reload -= dt) <= 0) me_.ammo = w.mag; }
        else if (me_.ammo <= 0 || (target < 0 && me_.ammo < w.mag / 3)) me_.reload = 2.f;
        botCd[i] -= dt;
        if (target >= 0 && me_.plate <= 0 && me_.reload <= 0 && m.br.t - me_.landT > 5) {
            const Player& o = m.p[target];
            if (botNade[i] > 0 && dist > 10 && dist < 26 && me_.seeT > .8f && frand() < dt * .12f) { botNade[i]--; throwNade(i, 0, b.x, b.y + 1.6f, b.z, std::sin(b.yaw) * dist * .55f, 6.f + (o.y - b.y) * .4f, std::cos(b.yaw) * dist * .55f); }
            if (botCd[i] <= 0 && dist < brRangeOf(b.weapon) && me_.seeT > REACT[diff] && std::fabs(wrapAng(want - b.yaw)) < .2f) {
                const bool slow = w.delay >= .35f || w.pellets > 1;
                if (me_.burst <= 0) me_.burst = slow ? 1 : 2 + rand() % (dist > 50 ? 3 : 6);
                me_.burst--; me_.ammo--;
                botCd[i] = me_.burst > 0 ? std::max(.09f, w.delay * 1.2f) : (slow ? w.delay + .35f : .35f + dist * .004f) + frand() * .3f;
                float chance = AIM[diff] * (slow ? .4f : .15f) * std::max(.12f, 1 - dist / (cat == 4 ? 320.f : 125.f));
                if (me_.seeT > 1.6f) chance *= 1.2f;
                if (o.br < 3) chance *= .25f; else if (o.crouch) chance *= .8f;
                if (w.pellets > 1 && dist > 14) chance *= .25f;
                const bool hit = frand() < chance; const float miss = hit ? 0.f : 1.6f;
                fireShot(i, o.x + (frand() - .5f) * miss, o.y + (o.crouch ? .8f : 1.3f) + (frand() - .3f) * miss * .6f, o.z + (frand() - .5f) * miss);
                const bool head = hit && frand() < .02f + .03f * diff;
                if (hit) damage(i, target, w.dmg * (w.pellets > 1 ? 4 : 1) * (head ? 1.6f : 1.f), head ? b.weapon | WF_HEAD : b.weapon);
            }
        }
        // ---- placa e kit quando esta seguro
        const bool safe = calmT[i] > 1.5f && (target < 0 || me_.coverT > 0);
        if (me_.plate > 0) { if (target >= 0 && dist < 8) me_.plate = 0; else { b.plating = 1; if ((me_.plate -= dt) <= 0) addPlate(i); } }
        else if (safe && b.plates > 0 && b.armor <= 100) me_.plate = PLATE_TIME;
        if (safe && b.hp < 65 && b.kits > 0 && me_.plate <= 0) { if ((me_.heal += dt) > 2.5f) { heal(i); me_.heal = 0; } } else me_.heal = 0;
        // ---- decidir para onde ir
        me_.coverT -= dt; me_.lootT -= dt;
        if (target >= 0) {
            if (hurt && diff > 0 && me_.coverT <= 0) {   // ferido: procura um lugar que o inimigo nao veja
                const Player& o = m.p[target];
                for (int k = 0; k < 14; k++) {
                    const float a = frand() * 6.283f, r = 3 + frand() * 12, cx = b.x + std::cos(a) * r, cz = b.z + std::sin(a) * r, cy = brFloor(cx, cz, b.y, .3f);
                    if (!brBlocked(cx, cz, cy, 1.7f, .35f) && !brSees(o.x, o.y + 1.6f, o.z, cx, cy + 1.f, cz)) { me_.coverX = cx; me_.coverZ = cz; me_.coverT = 4; break; }
                }
            }
            if (me_.coverT > 0 && hurt) { goX = me_.coverX; goZ = me_.coverZ; speed = std::hypot(goX - b.x, goZ - b.z) > .8f ? 5.2f : 0; if (speed == 0) b.crouch = 1; }
            else {
                const float keep = w.pellets > 1 ? 5.f : cat == 2 ? 16.f : cat == 4 ? 80.f : 38.f;
                if (dist > keep + 8 || mustMove) { goX = mustMove ? m.br.ncx : m.p[target].x; goZ = mustMove ? m.br.ncz : m.p[target].z; speed = 3.6f; }
                else if (dist < keep * .4f) { goX = b.x * 2 - m.p[target].x; goZ = b.z * 2 - m.p[target].z; speed = 2.8f; }
                if ((me_.strafeT -= dt) <= 0) { me_.strafeT = .35f + frand() * .8f; me_.strafe = frand() < .5f ? -1.f : 1.f; }
                side = me_.strafe * (diff ? 2.2f : 1.f);
                if (cat == 4 && me_.burst == 0 && botCd[i] < .3f) { side = 0; speed = 0; b.crouch = 1; }
                else if (diff >= 2 && dist > 45 && std::fmod(m.br.t * .5f + i * .37f, 1.f) < .3f) { b.crouch = 1; side = 0; }
            }
        } else {
            if (mustMove) { goX = m.br.ncx + std::sin(i * 2.4f) * m.br.nr * .5f; goZ = m.br.ncz + std::cos(i * 2.4f) * m.br.nr * .5f; speed = 5.6f; }
            else {
                if (me_.lootT <= 0) {   // pensa no loot uma vez por segundo
                    me_.lootT = 1.f + frand() * .4f; me_.loot = -1;
                    if (b.weapon == PISTOL) me_.loot = brNearestLoot(b.x, b.y, b.z, 220, BL_GUN);
                    if (me_.loot < 0 && b.plates < 2) me_.loot = brNearestLoot(b.x, b.y, b.z, 35, BL_PLATE);
                    if (me_.loot < 0 && b.kits < 1) me_.loot = brNearestLoot(b.x, b.y, b.z, 25, BL_KIT);
                }
                if (me_.loot >= 0 && !brTaken(me_.loot)) { goX = brLoot[me_.loot].x; goZ = brLoot[me_.loot].z; speed = 4.6f; }
                else if (me_.memT > 0 && b.weapon != PISTOL) { goX = me_.seenX; goZ = me_.seenZ; speed = 4.2f; if (std::hypot(goX - b.x, goZ - b.z) < 3) me_.memT = 0; }
                else {
                    if (std::hypot(me_.goX - b.x, me_.goZ - b.z) < 3) { const float a = frand() * 6.283f, r = 20 + frand() * 60; me_.goX = std::max(30.f, std::min(BR_WS - 30, b.x + std::cos(a) * r)); me_.goZ = std::max(30.f, std::min(BR_WS - 30, b.z + std::sin(a) * r));
                        if (std::hypot(me_.goX - m.br.ncx, me_.goZ - m.br.ncz) > m.br.nr) { me_.goX = m.br.ncx; me_.goZ = m.br.ncz; } }
                    goX = me_.goX; goZ = me_.goZ; speed = 3.4f;
                }
            }
        }
        if (me_.plate > 0) speed = std::min(speed, 2.f);
        if (me_.loot >= 0 && !brTaken(me_.loot) && std::hypot(brLoot[me_.loot].x - b.x, brLoot[me_.loot].z - b.z) < 1.8f) {
            const int got = me_.loot; if (brTake(i, got) && brLoot[got].type == BL_GUN) { me_.ammo = WEAPONS[b.weapon].mag; me_.reload = 0; }
            me_.loot = -1;
        }
        // ---- andar desviando de paredes
        float moveA = std::atan2(goX - b.x, goZ - b.z);
        if (me_.avoidT > 0) { me_.avoidT -= dt; moveA = me_.avoidA; }
        else if (speed > 0) {
            static const float OFF[8] = {0, .6f, -.6f, 1.2f, -1.2f, 1.9f, -1.9f, 3.14f};
            for (float o : OFF) { const float a = moveA + o * (i % 2 ? 1.f : -1.f);
                if (!brBlocked(b.x + std::sin(a) * 1.3f, b.z + std::cos(a) * 1.3f, b.y, 1.7f, .35f)) { if (o != 0) { me_.avoidA = a; me_.avoidT = .25f; } moveA = a; break; } }
        }
        if (target < 0) want = speed > 0 ? moveA : (me_.memT > 0 ? std::atan2(me_.seenX - b.x, me_.seenZ - b.z) : wrapAng(b.yaw + dt));
        const float turn = TURN[diff] * dt, diffAng = wrapAng(want - b.yaw);
        b.yaw = wrapAng(b.yaw + std::max(-turn, std::min(turn, diffAng)));
        if (b.y < -.3f) speed *= .55f;   // na agua anda devagar
        const float nx = b.x + (std::sin(moveA) * speed - std::cos(b.yaw) * side) * dt, nz = b.z + (std::cos(moveA) * speed + std::sin(b.yaw) * side) * dt;
        if (!brBlocked(nx, b.z, b.y, 1.7f, .35f)) b.x = nx;
        if (!brBlocked(b.x, nz, b.y, 1.7f, .35f)) b.z = nz;
        const float floor = brFloor(b.x, b.z, b.y, .3f);
        if (b.y > floor + .02f || me_.vy > 0) { me_.vy -= 15 * dt; b.y += me_.vy * dt; if (b.y < floor) { b.y = floor; me_.vy = 0; } } else { b.y = floor; me_.vy = 0; }
        if ((me_.stuckT += dt) > 1.2f) {   // preso: pula e tenta outro caminho
            if (speed > 1 && std::hypot(b.x - me_.lx, b.z - me_.lz) < .6f) { me_.vy = 5.8f; b.y += .05f; me_.avoidA = frand() * 6.283f; me_.avoidT = 1.f; me_.loot = -1; me_.lootT = 4; me_.goX = b.x + std::sin(me_.avoidA) * 25; me_.goZ = b.z + std::cos(me_.avoidA) * 25; }
            me_.stuckT = 0; me_.lx = b.x; me_.lz = b.z;
        }
    }
}
static void updatePickups(float dt);
static void updateRules(float dt) {
    if (m.mode == M_BR) { brRules(dt); return; }
    for (int i = 0; i < MAXP; i++) { protT[i] -= dt; shotAge[i] -= dt; calmT[i] += dt; }
    if (m.winner >= 0) return;
    if (m.mode == M_TRAIN || m.mode == M_ARMS) {
        updatePickups(dt);
        for (int i = 0; i < MAXP; i++) if (m.p[i].alive && calmT[i] > 6 && m.p[i].hp < 100) m.p[i].hp = std::min(100.f, m.p[i].hp + 12 * dt);   // vida volta sozinha
        for (int i = 0; i < MAXP; i++) if (m.p[i].active && !m.p[i].alive && (deadT[i] += dt) > 3) spawn(i);
        if (m.mode == M_ARMS) for (int t = 0; t < 2; t++) if (m.score[t] >= 40) m.winner = t;
        return;
    }
    if (m.breakTimer > 0) {
        if ((m.breakTimer -= dt) <= 0) { m.round++; startRound(); }
        return;
    }
    if (m.freeze > 0) { m.freeze = std::max(0.f, m.freeze - dt); return; }
    int planter = -1, defuser = -1;
    for (int i = 0; i < MAXP; i++) if (m.p[i].active && m.p[i].use) {
        if (canPlant(m.p[i])) planter = i;
        if (canDefuse(m.p[i])) defuser = i;
    }
    m.plantT = planter >= 0 ? m.plantT + dt : 0;
    m.defuseT = defuser >= 0 ? m.defuseT + dt : 0;
    if (planter >= 0 && m.plantT >= 3) {
        m.planted = 1; m.bombT = 40; m.bombX = m.p[planter].x; m.bombZ = m.p[planter].z; m.plantT = 0;
        m.p[planter].money = std::min(16000, m.p[planter].money + 300);
    }
    if (m.planted) m.bombT -= dt; else m.roundTime -= dt;
    int alive[2] = {0, 0};
    for (auto& p : m.p) if (p.active && p.alive) alive[p.team]++;
    int win;   // azul defende, laranja planta
    if (m.planted && m.defuseT >= 5) { win = 0; m.defused = 1; }
    else if (m.planted && m.bombT <= 0) { win = 1; m.exploded = 1; }
    else if (!alive[0] && !alive[1]) win = m.planted ? 1 : 2;
    else if (!alive[0]) win = 1;
    else if (!alive[1] && !m.planted) win = 0;
    else if (!m.planted && m.roundTime <= 0) win = 0;
    else return;
    m.roundWinner = win;
    if (win < 2) m.score[win]++;
    if (win < 2) { m.lossStreak[win] = 0; if (m.lossStreak[1 - win] < 4) m.lossStreak[1 - win]++; }
    for (auto& p : m.p) if (p.active) p.money = std::min(16000, p.money + (p.team == win ? 3000 : 1400 + 500 * m.lossStreak[p.team]));   // bonus de derrotas seguidas
    int need = m.rounds / 2 + 1;
    if (m.score[0] >= need) m.winner = 0;
    else if (m.score[1] >= need) m.winner = 1;
    else if (m.round >= m.rounds) m.winner = m.score[0] == m.score[1] ? 2 : (m.score[0] > m.score[1] ? 0 : 1);
    else m.breakTimer = 4;
}

// ===================== CONTA, ETIQUETAS E FOTO =====================
// ETIQUETAS: DEV so funciona com o ID do dono. TESTER: troque o 0 pelo ID do tester.
const unsigned int ID_TESTER = 0u;
enum { TAG_NONE, TAG_DEV, TAG_TESTER };
static bool tagAllowed(unsigned int id, int tag) {
    return (tag == TAG_DEV && id == ID_RESERVADO) || (tag == TAG_TESTER && ID_TESTER != 0 && id == ID_TESTER);
}
static const char* tagText(int tag) { return tag == TAG_DEV ? " (dev)" : tag == TAG_TESTER ? " (tester)" : ""; }
// texto com as cores do arco-iris correndo
static void rgbText(float x, float y, const std::string& s, float px) {
    const float t = (float)GetTime();
    for (size_t i = 0; i < s.size(); i++) {
        const Color c = ColorFromHSV(std::fmod(t * 140.f + i * 24.f, 360.f), .85f, 1.f);
        color(c.r / 255.f, c.g / 255.f, c.b / 255.f);
        const std::string one(1, s[i]);
        text(x + (i ? textW(s.substr(0, i), px) + px : 0.f), y, one, px);
    }
    color(1, 1, 1);
}
// nome com etiqueta: quem tem etiqueta aparece em RGB, os outros na cor atual (r,g,b)
static float nameW(const std::string& name, int tag, float px) { return textW(name + tagText(tag), px); }
static void drawName(float x, float y, const std::string& name, int tag, float px, float r = 1, float g = 1, float b = 1) {
    if (tag) rgbText(x, y, name + tagText(tag), px);
    else { color(r, g, b); text(x, y, name, px); color(1, 1, 1); }
}

// arquivos do perfil ficam na mesma pasta do ID (pasta do usuario)
static std::string dataFile(const char* name) {
    std::string p = profilePath();
    const size_t cut = p.find_last_of("/\\");
#ifdef _WIN32
    return (cut == std::string::npos ? std::string() : p.substr(0, cut + 1)) + name;
#else
    return (cut == std::string::npos ? std::string() : p.substr(0, cut + 1)) + "." + name;
#endif
}
// nivel da CONTA: 1 a 100. Depois do 50 cada nivel pede bem mais
static int accXp = 0, myTag = TAG_NONE;
static int accNeed(int lv) { return lv < 50 ? 100 + 20 * lv : 2500 + 250 * (lv - 50); }
static int accLevel(int xp, int* into = nullptr) {
    int lv = 1;
    while (lv < 100 && xp >= accNeed(lv)) xp -= accNeed(lv++);
    if (into) *into = xp;
    return lv;
}
static int accMaxXp() { int t = 0; for (int lv = 1; lv < 100; lv++) t += accNeed(lv); return t; }
static void saveAccount() { std::ofstream f(dataFile("striker_conta.txt")); f << accXp << ' ' << myTag << '\n'; }
static void addAccountXp(int n) {
    const int before = accLevel(accXp);
    accXp = std::min(accMaxXp(), accXp + n);
    if (accLevel(accXp) > before) { toast("CONTA SUBIU PARA O NIVEL " + std::to_string(accLevel(accXp))); sfx(sndJingle); }
    saveAccount();
}
static void loadAccount() {
    std::ifstream f(dataFile("striker_conta.txt"));
    if (!(f >> accXp >> myTag)) {   // primeira vez: aproveita o que voce ja jogou
        accXp = st.kills * 100 + st.wins * 500; myTag = profileId == ID_RESERVADO ? TAG_DEV : TAG_NONE;
    }
    accXp = std::max(0, std::min(accMaxXp(), accXp));
    if (!tagAllowed(profileId, myTag)) myTag = TAG_NONE;
}
static int shownTag(unsigned int id, int tag) { return tagAllowed(id, tag) ? tag : TAG_NONE; }

// foto do perfil: quadrada 128x128, e uma copia 48x48 que vai para os amigos
static const int FOTO_NET = 48;
static Texture2D myPhoto = {};
static unsigned char myThumb[FOTO_NET * FOTO_NET * 3] = {};
static bool hasPhoto = false;
static Image squareImage(Image img, int size) {
    const int side = std::min(img.width, img.height);
    ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8);
    ImageCrop(&img, {(float)((img.width - side) / 2), (float)((img.height - side) / 2), (float)side, (float)side});
    ImageResize(&img, size, size);
    return img;
}
static void usePhoto(Image img) {   // recebe uma imagem 128x128 RGB
    if (myPhoto.id) UnloadTexture(myPhoto);
    myPhoto = LoadTextureFromImage(img);
    Image mini = ImageCopy(img); ImageResize(&mini, FOTO_NET, FOTO_NET); ImageFormat(&mini, PIXELFORMAT_UNCOMPRESSED_R8G8B8);
    std::memcpy(myThumb, mini.data, sizeof myThumb); UnloadImage(mini);
    hasPhoto = true;
}
static void loadPhoto() {
    const std::string f = dataFile("striker_foto.png");
    if (!FileExists(f.c_str())) return;
    Image img = LoadImage(f.c_str()); if (!img.data) return;
    img = squareImage(img, 128); usePhoto(img); UnloadImage(img);
}
// Windows: a raylib normalmente nao abre JPG, entao o proprio Windows converte (pares "origem|destino")
static void windowsConvert(const std::vector<std::pair<std::string, std::string>>& jobs) {
#ifdef _WIN32
    if (jobs.empty()) return;
    const std::string list = dataFile("striker_fotos.lst");
    { std::ofstream f(list); for (const auto& j : jobs) f << j.first << '|' << j.second << '\n'; }
    _putenv_s("STRIKER_LIST", list.c_str());   // o nome dos arquivos nunca entra no comando
    std::system("powershell -NoProfile -WindowStyle Hidden -Command \"Add-Type -AssemblyName System.Drawing; Get-Content -LiteralPath $env:STRIKER_LIST -Encoding Default | ForEach-Object { $a = $_.Split('|'); try { $i = [Drawing.Image]::FromFile($a[0]); if ($i.PropertyIdList -contains 274) { $o = $i.GetPropertyItem(274).Value[0]; if ($o -eq 3) { $i.RotateFlip('Rotate180FlipNone') } elseif ($o -eq 6) { $i.RotateFlip('Rotate90FlipNone') } elseif ($o -eq 8) { $i.RotateFlip('Rotate270FlipNone') } }; $s = [Math]::Min($i.Width, $i.Height); $b = New-Object Drawing.Bitmap 128,128; $g = [Drawing.Graphics]::FromImage($b); $g.DrawImage($i, (New-Object Drawing.Rectangle 0,0,128,128), [int](($i.Width-$s)/2), [int](($i.Height-$s)/2), [int]$s, [int]$s, [Drawing.GraphicsUnit]::Pixel); $b.Save($a[1], [Drawing.Imaging.ImageFormat]::Png); $g.Dispose(); $b.Dispose(); $i.Dispose() } catch {} }\"");
    std::remove(list.c_str());
#else
    (void)jobs;
#endif
}
static bool setPhotoFrom(const std::string& path) {
    Image img = LoadImage(path.c_str());
    if (!img.data) {
        const std::string tmp = dataFile("striker_conv.png"); std::remove(tmp.c_str());
        windowsConvert({{path, tmp}});
        if (FileExists(tmp.c_str())) img = LoadImage(tmp.c_str());
        std::remove(tmp.c_str());
    }
    if (!img.data) return false;
    img = squareImage(img, 128);
    ExportImage(img, dataFile("striker_foto.png").c_str());
    usePhoto(img); UnloadImage(img);
    return true;
}

// ===================== REDE (UDP: rede local e Tailscale) =====================
const unsigned MAGIC = 0x4252533D;
const unsigned short PORT = 27777;
enum { PK_JOIN, PK_STATE, PK_HIT, PK_SNAP, PK_BUY, PK_QUERY, PK_INFO, PK_HEAL, PK_NADE, PK_PLATE, PK_LOOT, PK_USE };
struct NadeMsg { unsigned magic; int type, owner, kind; float v[6]; };
struct Packet { unsigned magic; int type, id, target, weapon, country; float dmg; Player pl; };
struct Snapshot { unsigned magic; int type, id; Match m; };
struct Query { unsigned magic; int type; };
struct Info { unsigned magic; int type, players, maxP, rounds, round, map, country; unsigned host; int wait; };
static SOCKET sock = INVALID_SOCKET;
static bool isClient = false, joined = false;
static sockaddr_in hostAddr, peers[MAXP];
static bool hasPeer[MAXP];
static float peerSilence[MAXP], netSilence = 0, sendT = 0;

static void nonBlocking(SOCKET s) {
#ifdef _WIN32
    u_long nb = 1; ioctlsocket(s, FIONBIO, &nb);
#else
    fcntl(s, F_SETFL, O_NONBLOCK);
#endif
}
static void netClose() {
    if (sock != INVALID_SOCKET) closesocket(sock);
    sock = INVALID_SOCKET; isClient = joined = false; memset(hasPeer, 0, sizeof hasPeer);
}
static bool netOpen(bool host, const std::string& ip) {
    netClose();
    sock = socket(AF_INET, SOCK_DGRAM, 0); if (sock == INVALID_SOCKET) return false;
    nonBlocking(sock);
    sockaddr_in a = {}; a.sin_family = AF_INET;
    if (host) {
        a.sin_addr.s_addr = INADDR_ANY; a.sin_port = htons(PORT);
        if (bind(sock, (sockaddr*)&a, sizeof a) != 0) { netClose(); return false; }
    } else {
        a.sin_port = htons(PORT);
        if (inet_pton(AF_INET, ip.c_str(), &a.sin_addr) != 1) { netClose(); return false; }
        hostAddr = a; isClient = true;
    }
    return true;
}
template <class T> static void sendTo(const T& d, const sockaddr_in& a) {
    sendto(sock, (const char*)&d, sizeof d, 0, (const sockaddr*)&a, sizeof a);
}
static void netUpdate(float dt) {
    if (sock == INVALID_SOCKET) return;
    static char buf[sizeof(Snapshot) + 16];
    netSilence += dt; sendT += dt;
    for (int errors = 0, count = 0; count < 200; count++) {
        sockaddr_in from = {}; socklen_t len = sizeof from;
        int n = (int)recvfrom(sock, buf, sizeof buf, 0, (sockaddr*)&from, &len);
        if (n <= 0) { if (++errors < 16) continue; break; }
        auto same = [&](const sockaddr_in& a) { return a.sin_addr.s_addr == from.sin_addr.s_addr && a.sin_port == from.sin_port; };
        if (isClient && n == (int)sizeof(NadeMsg)) {
            NadeMsg g; memcpy(&g, buf, sizeof g);
            if (g.magic == MAGIC && g.type == PK_NADE && same(hostAddr)) throwNade(g.owner >= 0 && g.owner < MAXP ? g.owner : 0, g.kind, g.v[0], g.v[1], g.v[2], g.v[3], g.v[4], g.v[5]);
        } else if (isClient && n >= (int)(offsetof(Snapshot, m) + offsetof(Match, p)) && n <= (int)sizeof(Snapshot)) {
            const int base = (int)(offsetof(Snapshot, m) + offsetof(Match, p));
            static Snapshot s; s = Snapshot(); memcpy(&s, buf, n);
            if (s.m.maxP < 0 || s.m.maxP > MAXP || n != base + s.m.maxP * (int)sizeof(Player)) continue;
            if (s.magic != MAGIC || !same(hostAddr) || s.id <= 0 || s.id >= MAXP || s.m.map < 0 || s.m.map >= NMAPS) continue;
            Player mine = m.p[s.id]; bool keep = joined && mine.spawnSeq == s.m.p[s.id].spawnSeq;
            if (s.m.mode == M_BR) brBuild();
            m = s.m; me = s.id; mapId = m.map; joined = true; netSilence = 0;
            if (keep) {   // posicao e mira sao do proprio cliente
                Player& p = m.p[me];
                p.shotSeq = mine.shotSeq; p.sx = mine.sx; p.sy = mine.sy; p.sz = mine.sz;
                p.x = mine.x; p.y = mine.y; p.z = mine.z; p.yaw = mine.yaw; p.pitch = mine.pitch; p.crouch = mine.crouch; p.use = mine.use; p.br = mine.br; p.hold = mine.hold;
                if (!m.buy) { p.weapon = mine.weapon; p.weapon2 = mine.weapon2; p.slot = mine.slot; }
                else if (swapAsked > GetTime() && mine.slot != p.slot && p.weapon2 >= 0) { std::swap(p.weapon, p.weapon2); p.slot = mine.slot; }   // troca ainda a caminho
            }
        } else if (!isClient && n == (int)sizeof(Query)) {
            Query q; memcpy(&q, buf, sizeof q);
            if (q.magic != MAGIC || q.type != PK_QUERY) continue;
            int humans = 0; for (const auto& p : m.p) if (p.active && !p.bot) humans++;
            const int wait = m.mode != M_BR ? 0 : m.br.wait > 0 ? (int)m.br.wait + 1 : m.br.t <= BR_INTRO + 12 && m.winner < 0 ? 0 : -1;
            Info in = {MAGIC, PK_INFO, humans, m.maxP, m.rounds, m.round, m.mode == M_BR ? 99 : m.map, sv.country, profileId, wait};
            sendTo(in, from);
        } else if (!isClient && n == (int)sizeof(Packet)) {
            Packet k; memcpy(&k, buf, sizeof k);
            if (k.magic != MAGIC) continue;
            int id = -1;
            for (int i = 1; i < MAXP; i++) if (hasPeer[i] && same(peers[i])) id = i;
            if (id < 0 && k.type == PK_JOIN && k.country == sv.country && (m.mode == M_ROOM || m.mode == M_BR)) {
                // Impede exceder o limite da sala e evita colocar todos no mesmo time.
                for (int i = 1; i < std::min(MAXP, m.maxP) && id < 0; i++)
                    if (!hasPeer[i] && (!m.p[i].active || m.p[i].bot)) id = i;
                if (id >= 0) {
                    int requested = k.id == 1 ? 1 : 0;
                    int team = m.mode == M_BR ? (brSquad ? 0 : id) : balancedTeam(requested);
                    peers[id] = from; hasPeer[id] = true; peerSilence[id] = 0;
                    addPlayer(id, 0, team);
                    if (m.mode == M_BR ? m.br.t > BR_INTRO + 12 : m.freeze <= 0) m.p[id].alive = 0; // entra no proximo round
                }
            }
            if (id < 0) continue;
            peerSilence[id] = 0;
            Player& p = m.p[id];
            if (k.type == PK_STATE || k.type == PK_JOIN) {
                if (k.pl.weapon < 0 || k.pl.weapon >= NW || !std::isfinite(k.pl.x) || !std::isfinite(k.pl.y) || !std::isfinite(k.pl.z) ||
                    std::fabs(k.pl.x) > (m.mode == M_BR ? BR_WS : MS * CELL) || std::fabs(k.pl.z) > (m.mode == M_BR ? BR_WS : MS * CELL)) continue;
                for (int c = 0; c < 6; c++) p.cosmetics[c] = (signed char)std::max(-1, std::min(5, (int)k.pl.cosmetics[c]));
                p.profileId = k.pl.profileId;
                std::memcpy(p.nickname, k.pl.nickname, sizeof p.nickname); p.nickname[sizeof p.nickname - 1] = 0;
                p.tag = (unsigned char)shownTag(k.pl.profileId, k.pl.tag);
                p.weaponCamo = std::max(0, std::min(NC - 1, k.pl.weaponCamo));
                for (int a = 0; a < NSLOT; ++a) p.weaponAtt[a] = std::max(0, std::min(NPART[a] - 1, k.pl.weaponAtt[a]));
                if (!m.buy && k.pl.weapon >= 0 && k.pl.weapon < NW) p.weapon = k.pl.weapon;
            }
            if (k.type == PK_NADE && p.alive) throwNade(id, k.weapon, p.x, p.y + 1.6f, p.z, std::max(-25.f, std::min(25.f, k.pl.sx)), std::max(-25.f, std::min(25.f, k.pl.sy)), std::max(-25.f, std::min(25.f, k.pl.sz)));
            if (k.type == PK_STATE && k.pl.spawnSeq == p.spawnSeq && p.alive) {
                p.x = k.pl.x; p.y = k.pl.y; p.z = k.pl.z; p.yaw = k.pl.yaw; p.crouch = k.pl.crouch; p.use = k.pl.use; p.plating = k.pl.plating ? 1 : 0;
                if (m.mode == M_BR) p.br = (unsigned char)std::min(3, (int)k.pl.br);
                p.hold = (unsigned char)std::min(4, (int)k.pl.hold);
                if (!m.buy) { p.slot = k.pl.slot & 1; p.weapon2 = k.pl.weapon2 >= 0 && k.pl.weapon2 < NW ? k.pl.weapon2 : -1; }
                if (k.pl.shotSeq != p.shotSeq) { p.shotSeq = k.pl.shotSeq; p.sx = k.pl.sx; p.sy = k.pl.sy; p.sz = k.pl.sz; }
                if (!m.buy && k.pl.weapon >= 0 && k.pl.weapon < NW) p.weapon = k.pl.weapon;
            }
            if (k.type == PK_HIT && k.dmg > 0 && k.dmg <= 250) damage(id, k.target, k.dmg, !m.buy || (k.weapon & 63) >= NW ? k.weapon : (p.weapon | (k.weapon & WF_HEAD)));
            if (k.type == PK_BUY) tryBuy(id, k.weapon);
            if (k.type == PK_HEAL) heal(id);
            if (k.type == PK_PLATE) addPlate(id);
            if (k.type == PK_LOOT && m.mode == M_BR) brTake(id, k.target);
            if (k.type == PK_USE && m.mode == M_BR) useGear(id, k.target);
            if (k.type == PK_USE && m.buy && k.target == 3 && (k.weapon & 1) != p.slot && p.weapon2 >= 0) { std::swap(p.weapon, p.weapon2); p.slot = k.weapon & 1; }
        }
    }
    if (!isClient) for (int i = 1; i < MAXP; i++)
        if (hasPeer[i] && (peerSilence[i] += dt) > 5) { hasPeer[i] = false; m.p[i].bot = 1; }
    if (sendT < (m.mode == M_BR && !isClient ? 0.05f : 0.033f)) return;
    sendT = 0;
    if (isClient) {
        m.p[me].profileId = profileId; m.p[me].tag = (unsigned char)myTag;
        std::snprintf(m.p[me].nickname, sizeof m.p[me].nickname, "%s", nick.c_str());
        int cw = std::max(0, std::min(NW - 1, m.p[me].weapon));
        m.p[me].weaponCamo = sv.camo[cw];
        for (int a = 0; a < NSLOT; ++a) m.p[me].weaponAtt[a] = sv.att[cw][a];
        Packet k = {MAGIC, joined ? PK_STATE : PK_JOIN, joined ? me : sv.roomTeam, 0, 0, sv.country, 0, m.p[me]};
        sendTo(k, hostAddr);
    } else {
        m.p[0].profileId = profileId; m.p[0].tag = (unsigned char)myTag;
        std::snprintf(m.p[0].nickname, sizeof m.p[0].nickname, "%s", nick.c_str());
        int cw = std::max(0, std::min(NW - 1, m.p[0].weapon));
        m.p[0].weaponCamo = sv.camo[cw];
        for (int a = 0; a < NSLOT; ++a) m.p[0].weaponAtt[a] = sv.att[cw][a];
        static Snapshot s;
        for (int i = 1; i < MAXP; i++) if (hasPeer[i]) { s.magic = MAGIC; s.type = PK_SNAP; s.id = i; s.m = m;
            sendto(sock, (const char*)&s, (int)(offsetof(Snapshot, m) + offsetof(Match, p) + std::max(0, std::min(MAXP, m.maxP)) * sizeof(Player)), 0, (const sockaddr*)&peers[i], sizeof peers[i]); }
    }
}

// ===================== BUSCA DE SERVIDORES (Tailscale) =====================
struct Server { std::string ip; Info info; };
static std::vector<std::string> scanIps;
static std::vector<Server> servers;
static SOCKET scanSock = INVALID_SOCKET;
static float scanT = 0;
static std::vector<std::string> tailscaleIps(const char* command) {
    std::vector<std::string> out;
#ifdef _WIN32
    FILE* f = _popen(command, "r");
#else
    FILE* f = popen(command, "r");
#endif
    if (!f) return out;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char ip[64] = {};
        if (sscanf(line, "%63s", ip) == 1 && !strncmp(ip, "100.", 4)) out.push_back(ip);
    }
#ifdef _WIN32
    _pclose(f);
#else
    pclose(f);
#endif
    return out;
}
static void scanSend() {
    Query q = {MAGIC, PK_QUERY};
    for (const auto& ip : scanIps) {
        sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_port = htons(PORT);
        if (inet_pton(AF_INET, ip.c_str(), &a.sin_addr) == 1) sendto(scanSock, (const char*)&q, sizeof q, 0, (const sockaddr*)&a, sizeof a);
    }
}
static void scanStart() {
    servers.clear(); scanIps = tailscaleIps("tailscale status");
    { std::ifstream f("striker_ip.txt"); std::string last; if (f >> last) scanIps.push_back(last); }   // ultimo servidor (celular nao tem "tailscale status")
    if (scanIps.empty()) scanIps.push_back("127.0.0.1");
    if (scanSock == INVALID_SOCKET) { scanSock = socket(AF_INET, SOCK_DGRAM, 0); if (scanSock != INVALID_SOCKET) nonBlocking(scanSock); }
    scanT = 0; scanSend();
}
static void scanUpdate(float dt) {
    if (scanSock == INVALID_SOCKET) return;
    if ((scanT += dt) > 1.5f) { scanT = 0; scanSend(); }
    for (int errors = 0, count = 0; count < 100; count++) {
        Info in; sockaddr_in from = {}; socklen_t len = sizeof from;
        int n = (int)recvfrom(scanSock, (char*)&in, sizeof in, 0, (sockaddr*)&from, &len);
        if (n <= 0) { if (++errors < 16) continue; break; }
        if (n != (int)sizeof in || in.magic != MAGIC || in.type != PK_INFO || in.map < 0 || (in.map >= NMAPS && in.map != 99) || in.country < 0 || in.country >= NCOUNTRY ||
            in.maxP < 2 || in.maxP > MAXP || in.players < 0 || in.players > in.maxP || in.rounds < 2 || in.rounds > 30 || in.round < 1 || in.round > in.rounds) continue;
        char ip[64] = {}; inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        bool found = false;
        for (auto& sr : servers) if (sr.ip == ip) { sr.info = in; found = true; }
        if (!found) servers.push_back({ip, in});
    }
}

// ===================== AMIGOS ONLINE (porta 27778, rede local e Tailscale) =====================
// Cada jogo aberto responde com o seu "cartao": nome, foto, nivel, etiqueta e arsenal.
const unsigned CMAGIC = 0x43524431;
const unsigned short CARD_PORT = 27778;
struct Card {
    unsigned int id; char nick[16]; int accXp; unsigned char tag, hasPhoto, hosting, country;
    int xp[NW]; unsigned char camo[NW], att[NW][NSLOT];
    unsigned char photo[FOTO_NET * FOTO_NET * 3];
};
const int CHUNK = 1000, NCHUNK = (int)((sizeof(Card) + CHUNK - 1) / CHUNK);
struct CardMsg { unsigned magic; int type, part; unsigned char data[CHUNK]; };
struct CardHead { unsigned magic; int type; };
struct Peer { std::string ip; Card card; float age; Texture2D photo; };
static std::vector<Peer> peersOnline;
struct Incoming { std::string ip; std::vector<unsigned char> buf; unsigned got; };
static std::vector<Incoming> incoming;
static SOCKET cardSock = INVALID_SOCKET;
static std::vector<std::string> cardIps;
static float cardT = 99;

static bool privateIp(const sockaddr_in& a) {   // so conversa com rede local e Tailscale
    const unsigned v = ntohl(a.sin_addr.s_addr), b1 = v >> 24, b2 = (v >> 16) & 255;
    return b1 == 10 || b1 == 127 || (b1 == 192 && b2 == 168) || (b1 == 172 && b2 >= 16 && b2 < 32) || (b1 == 100 && b2 >= 64 && b2 < 128);
}
static void cardRefresh() {
    cardIps = tailscaleIps("tailscale status"); cardIps.push_back("127.0.0.1"); cardT = 99;
}
static void cardOpen() {
    if (cardSock != INVALID_SOCKET) return;
    cardSock = socket(AF_INET, SOCK_DGRAM, 0); if (cardSock == INVALID_SOCKET) return;
    nonBlocking(cardSock);
    sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_addr.s_addr = INADDR_ANY; a.sin_port = htons(CARD_PORT);
    if (bind(cardSock, (sockaddr*)&a, sizeof a) != 0) { closesocket(cardSock); cardSock = INVALID_SOCKET; return; }
    cardRefresh();
}
static Card myCard() {
    Card c = {};
    c.id = profileId; std::snprintf(c.nick, sizeof c.nick, "%s", nick.c_str());
    c.accXp = accXp; c.tag = (unsigned char)myTag; c.hasPhoto = hasPhoto; c.country = (unsigned char)sv.country;
    c.hosting = sock != INVALID_SOCKET && !isClient && m.mode == M_ROOM;
    for (int w = 0; w < NW; w++) { c.xp[w] = sv.xp[w]; c.camo[w] = (unsigned char)sv.camo[w]; for (int k = 0; k < NSLOT; k++) c.att[w][k] = (unsigned char)sv.att[w][k]; }
    std::memcpy(c.photo, myThumb, sizeof c.photo);
    return c;
}
static void cardStore(const std::string& ip, Card& c) {
    c.nick[sizeof c.nick - 1] = 0;
    for (char* s = c.nick; *s; s++) if (*s < 32 || *s > 126) *s = '?';
    if (c.id == profileId || !c.id) return;
    c.accXp = std::max(0, std::min(accMaxXp(), c.accXp)); c.tag = (unsigned char)shownTag(c.id, c.tag); if (c.country >= NCOUNTRY) c.country = 0;
    for (int w = 0; w < NW; w++) {
        c.xp[w] = std::max(0, std::min(100000000, c.xp[w])); if (c.camo[w] >= NC) c.camo[w] = 0;
        for (int k = 0; k < NSLOT; k++) if (c.att[w][k] >= NPART[k]) c.att[w][k] = 0;
    }
    Peer* p = nullptr;
    for (auto& q : peersOnline) if (q.card.id == c.id) p = &q;
    if (!p) { if (peersOnline.size() >= 32) return; peersOnline.push_back({ip, c, 0, Texture2D{}}); p = &peersOnline.back(); }
    const bool newPhoto = c.hasPhoto && (!p->photo.id || std::memcmp(p->card.photo, c.photo, sizeof c.photo) != 0);
    p->ip = ip; p->card = c; p->age = 0;
    if (newPhoto) {
        Image img = {c.photo, FOTO_NET, FOTO_NET, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8};
        if (p->photo.id) UnloadTexture(p->photo);
        p->photo = LoadTextureFromImage(img);
    }
}
static void cardUpdate(float dt, bool ask) {
    if (cardSock == INVALID_SOCKET) return;
    for (auto& p : peersOnline) p.age += dt;
    static std::vector<std::pair<unsigned, float>> answered;   // no maximo uma resposta por segundo por endereco
    for (auto& a : answered) a.second += dt;
    answered.erase(std::remove_if(answered.begin(), answered.end(), [](const std::pair<unsigned, float>& a) { return a.second > 1.f; }), answered.end());
    static CardMsg msg;
    for (int errors = 0, count = 0; count < 200; count++) {
        sockaddr_in from = {}; socklen_t len = sizeof from;
        const int n = (int)recvfrom(cardSock, (char*)&msg, sizeof msg, 0, (sockaddr*)&from, &len);
        if (n <= 0) { if (++errors < 8) continue; break; }
        if (n < (int)sizeof(CardHead) || msg.magic != CMAGIC || !privateIp(from)) continue;
        char ip[64] = {}; inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        if (msg.type == 1) {
            bool recent = false; for (const auto& a : answered) if (a.first == from.sin_addr.s_addr) recent = true;
            if (recent || answered.size() >= 64) continue;
            answered.push_back({from.sin_addr.s_addr, 0.f});
            const Card c = myCard(); const unsigned char* raw = (const unsigned char*)&c;
            for (int k = 0; k < NCHUNK; k++) {
                CardMsg r = {CMAGIC, 2, k, {}};
                std::memcpy(r.data, raw + k * CHUNK, std::min((size_t)CHUNK, sizeof c - k * CHUNK));
                sendto(cardSock, (const char*)&r, sizeof r, 0, (sockaddr*)&from, sizeof from);
            }
        } else if (msg.type == 2 && n == (int)sizeof msg && msg.part >= 0 && msg.part < NCHUNK) {
            Incoming* in = nullptr;
            for (auto& q : incoming) if (q.ip == ip) in = &q;
            if (!in) { if (incoming.size() >= 32) continue; incoming.push_back({ip, std::vector<unsigned char>(NCHUNK * CHUNK), 0u}); in = &incoming.back(); }
            if (msg.part == 0) in->got = 0;
            std::memcpy(in->buf.data() + msg.part * CHUNK, msg.data, CHUNK); in->got |= 1u << msg.part;
            if (in->got == (1u << NCHUNK) - 1) { static Card c; std::memcpy(&c, in->buf.data(), sizeof c); in->got = 0; cardStore(ip, c); }
        }
    }
    if (ask && (cardT += dt) > 4.f) {
        cardT = 0; const CardHead q = {CMAGIC, 1};
        for (const auto& ip : cardIps) {
            sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_port = htons(CARD_PORT);
            if (inet_pton(AF_INET, ip.c_str(), &a.sin_addr) == 1) sendto(cardSock, (const char*)&q, sizeof q, 0, (const sockaddr*)&a, sizeof a);
        }
    }
}
static const Peer* findPeer(unsigned int id) {
    for (const auto& p : peersOnline) if (p.card.id == id && p.age < 12.f) return &p;
    return nullptr;
}

// ===================== JOGADOR LOCAL =====================
static float cd = 0, reloadT = 0, velY = 0, slideT = 0, slideX = 0, slideZ = 0, ads = 0, kick = 0, bob = 0;
// movimento com inercia e camera
static float velX = 0, velZ = 0, slideSpeed = 0, slideCd = 0, eyeH = 1.65f, landDip = 0, fovKick = 0, camRoll = 0, swayX = 0, swayY = 0, moveAmt = 0;
static float mantleT = 0; static Vector3 mantleFrom, mantleTo;   // escalada de caixas
static const float MANTLE_TIME = .42f;
// aproxima v do alvo, no maximo "step" por chamada
static void approach(float& vx, float& vz, float tx, float tz, float step) {
    float dx = tx - vx, dz = tz - vz, d = std::hypot(dx, dz);
    if (d <= step || d <= 0) { vx = tx; vz = tz; } else { vx += dx / d * step; vz += dz / d * step; }
}
// sprint, recuo e "peso" da camera
static bool tacSprint = false;
static float fireBuf = 0, shiftTapT = 0, sprintOut = 0, sprintPose = 0, tacPose = 0, slideAge = 0;
static float recPendP = 0, recPendY = 0, recReturn = 0, sinceShot = 9, fovPunch = 0, rollPunch = 0, flashSeed = 0;
static int shotIdx = 0, hitKind = 0;   // hitKind: 0 vida, 1 colete
static float plateT = 0;   // colocando placa no colete
static void resetMove() {
    plateT = 0;
    tacSprint = false; shiftTapT = fireBuf = sprintOut = sprintPose = tacPose = slideAge = recPendP = recPendY = recReturn = fovPunch = rollPunch = 0; sinceShot = 9; shotIdx = 0;
    velX = velZ = velY = slideT = slideCd = slideSpeed = landDip = fovKick = camRoll = swayX = swayY = moveAmt = mantleT = 0; eyeH = 1.65f;
}
static float hitMark = 0, brokeMsg = 0, killMsg = 0, flashT = 0;
static float shotBloom = 0; // dispersao acumulada durante rajadas, recupera ao parar
static int ammo = 30, seenSeq = -1, seenKill = 0, seenBreak = 0;
static bool sprinting = false;
// Cada peca tem vantagem e desvantagem. recoil/spread/reload/sprint: menor e melhor; range/ads/move: maior e melhor
struct Mods { float recoil = 1, spread = 1, range = 1, ads = 1, move = 1, sprint = 1, reload = 1; };
static const float ADS_RATE[7] = {12.f, 11.f, 14.5f, 12.f, 7.5f, 8.f, 17.f};   // velocidade de mirar por classe
static float weightSpeed(int w) {   // peso da arma
    return w == 22 ? 1.05f : w == 25 ? .9f : w == 26 ? .8f : w == PISTOL ? 1.08f : (w == 4 || w == 15) ? .86f : (w == 3 || w == 21) ? .9f : (w == 1 || w == 6 || w == 7 || w == 8 || w == 14 || w == 19) ? 1.04f : 1.f;
}
static Mods modsFor(int w, const int* at) {
    //                     recuo  dispersao alcance mirar  andar  sair-corrida recarga
    static const Mods MUZ[6] = {{}, {.94f, .96f, 1.10f, .93f, 1, 1, 1},      // supressor
        {.70f, 1.10f, 1, .94f, 1, 1.05f, 1},      // compensador: muito controle, menos precisao
        {.82f, .84f, 1, .90f, 1, 1.06f, 1},       // freio
        {.90f, .86f, 1.20f, .84f, .97f, 1.10f, 1},   // silenciador pesado
        {.90f, .97f, 1, 1, 1, 1, 1}};             // oculta chama
    static const Mods STK[6] = {{}, {1.14f, 1, 1, 1.08f, 1.07f, .92f, 1},   // leve
        {.74f, .95f, 1, .88f, .94f, 1.08f, 1},    // pesada
        {1.08f, 1.18f, 1, 1.14f, 1.11f, .84f, 1},  // dobrada
        {.90f, .85f, 1, .96f, .98f, 1, 1},        // tatica
        {1.12f, 1.05f, 1, 1.06f, 1.10f, .86f, 1}};  // esqueleto
    static const Mods MAG[4] = {{}, {1, 1, 1, .95f, .98f, 1, 1.08f}, {1, 1, 1, .85f, .94f, 1.10f, 1.40f}, {1, 1, 1, 1.03f, 1, 1, .65f}};
    static const Mods GRP[4] = {{}, {.80f, 1, 1, .95f, 1, 1, 1}, {1.08f, 1, 1, 1.30f, 1, .92f, 1}, {.92f, .85f, 1, .90f, .97f, 1.05f, 1}};
    //                  nada  ponto holo  4x    3x    reflex verde delta ciano roxa term. 6x    arco
    static const float SIGHT_ADS[13] = {1, 1.02f, .97f, .88f, .92f, 1.05f, 1.02f, 1, .97f, .98f, .93f, .82f, .99f};
    Mods r;
    auto add = [&](const Mods& a) { r.recoil *= a.recoil; r.spread *= a.spread; r.range *= a.range; r.ads *= a.ads; r.move *= a.move; r.sprint *= a.sprint; r.reload *= a.reload; };
    if (hasSlot(w, SL_MUZZLE)) add(MUZ[std::clamp(at[SL_MUZZLE], 0, 5)]);
    if (hasSlot(w, SL_STOCK)) add(STK[std::clamp(at[SL_STOCK], 0, 5)]);
    if (hasSlot(w, SL_MAG)) add(MAG[std::clamp(at[SL_MAG], 0, 3)]);
    if (hasSlot(w, SL_GRIP)) add(GRP[std::clamp(at[SL_GRIP], 0, 3)]);
    r.ads *= SIGHT_ADS[std::clamp(at[SL_SIGHT], 0, 12)];
    return r;
}
static int magSize(int w) {
    int a = sv.att[w][SL_MAG], n = WEAPONS[w].mag;
    return a == 1 ? n * 14 / 10 : a == 2 ? n * 2 : n;
}
static bool isShotgun(int w) { return w == 2 || w == 16; }
static int curW();
struct Tracer { float ax, ay, az, bx, by, bz, t; };
static std::vector<Tracer> tracers;
static int seenShot[MAXP], lastW = -1, spec = -1;
static float hurtT = 0, lastLife = 250, upMsg = 0, beepT = 0, stepT = 0;
static int seenBoom = 0;
static float headT = 0, healT = 0;
static const float HEAL_TIME = 3.0f;

static void disc(float x, float y, float rx, float ry);
static int reserve = 90, grenades[3] = {1, 1, 1}, aimKind = -1;
static float reloadDur = 0, stamina = 1, breath = 3, knifeT = 0, inspectT = 0, swayAimX = 0, swayAimY = 0, heartT = 0, playAcc = 0;
static bool exhausted = false, adsOn = false, crouchOn = false;
static bool semiAuto = false, hudHidden = false;
static int slotAmmo[2] = {-1, -1}, slotRes[2] = {0, 0};
static float drawT = 0, coyote = 0, jumpBuf = 0, pingT = 0, radarT = 0;
static Vector3 pingPos;
static std::string deathInfo, deathName; static int deathTag = 0;
static int curW() { const int w = m.p[me].weapon; return w >= 0 && w < NW ? w : PISTOL; }
static int slotWp[2] = {-1, -1}, curSlot = 0;
static float stimT = 0, uavT = 0;
static void restock() { reserve = magSize(curW()) * (m.buy ? 4 : 8); grenades[0] = grenades[1] = grenades[2] = 1; stamina = 1; breath = 3; exhausted = adsOn = crouchOn = false; knifeT = inspectT = 0; aimKind = -1; }
static bool canPlantTeam(const Player& p) { return p.team == 1; }
// ===================== EXTRAS: COMBATE, EFEITOS E GRANADAS =====================
struct Nade { float x, y, z, vx, vy, vz, t; int owner, type; };   // 0 frag, 1 fumaca, 2 luz
struct Smoke { float x, y, z, t; };
struct Part3 { float x, y, z, vx, vy, vz, life, size, grav, r, g, b; };
struct Mark { float x, y, z; };
static std::vector<Nade> nades;
static std::vector<Smoke> smokes;
static std::vector<Part3> parts;
static std::vector<Mark> marks;
static float shakeT = 0, flashed = 0, pickT[4];
static const char* BOTNAMES[MAXP] = {"ALFA", "BRUNO", "CAIO", "DIEGO", "ENZO", "FELIPE", "GABI", "HUGO", "IGOR", "JOANA", "KAIO", "LARA",
    "MAX", "NINA", "OTTO", "PIETRA", "RAFA", "SOFIA", "TALES", "URI", "VITOR", "WILL", "XANDE", "YARA", "ZECA", "LUCAS", "MARINA", "NOAH", "BIA", "GUI"};
static int ptag(int i) { return i == me ? myTag : m.p[i].bot ? 0 : shownTag(m.p[i].profileId, m.p[i].tag); }
static std::string pname(int i) { if (i == me) return nick; if (m.p[i].bot) return BOTNAMES[i]; if (m.p[i].nickname[0]) return std::string(m.p[i].nickname); return "JOGADOR " + std::to_string(i); }
static void puff(float x, float y, float z, int n, float speed, float r, float g, float b, float size, float life, float grav) {
    for (int i = 0; i < n && parts.size() < (sv.quality == 0 ? 160u : sv.quality == 1 ? 260u : 420u); i++) parts.push_back({x, y, z, (frand() - .5f) * speed, (frand() - .2f) * speed, (frand() - .5f) * speed, life * (.5f + frand() * .5f), size, grav, r, g, b});
}
static bool smoked(float ax, float ay, float az, float bx, float by, float bz) {   // a linha de visao cruza alguma fumaca?
    for (const auto& s : smokes) {
        float dx = bx - ax, dy = by - ay, dz = bz - az, l = dx * dx + dy * dy + dz * dz; if (l <= 0) continue;
        float k = std::max(0.f, std::min(1.f, ((s.x - ax) * dx + (s.y - ay) * dy + (s.z - az) * dz) / l));
        float ex = ax + dx * k - s.x, ey = ay + dy * k - s.y, ez = az + dz * k - s.z;
        if (ex * ex + ey * ey + ez * ez < 2.6f * 2.6f) return true;
    }
    return false;
}
// move a granada quicando nas paredes; devolve true se quicou
static bool nadeStep(Nade& n, float dt) {
    bool hit = false;
    n.vy -= 14 * dt;
    if (m.mode == M_BR) {
        float nx = n.x + n.vx * dt; if (brPointSolid(nx, n.y, n.z)) { n.vx *= -.45f; hit = true; } else n.x = nx;
        float nz = n.z + n.vz * dt; if (brPointSolid(n.x, n.y, nz)) { n.vz *= -.45f; hit = true; } else n.z = nz;
        float ny = n.y + n.vy * dt; if (brPointSolid(n.x, ny - .08f, n.z)) { if (n.vy < -2) hit = true; n.vy *= -.35f; n.vx *= .7f; n.vz *= .7f; } else n.y = ny;
        return hit;
    }
    float nx = n.x + n.vx * dt; if (n.y < cellH(nx, n.z)) { n.vx *= -.45f; hit = true; } else n.x = nx;
    float nz = n.z + n.vz * dt; if (n.y < cellH(n.x, nz)) { n.vz *= -.45f; hit = true; } else n.z = nz;
    float ny = n.y + n.vy * dt, floor = cellH(n.x, n.z) + .08f;
    if (ny < floor) { if (n.vy < -2) hit = true; n.y = floor; n.vy *= -.35f; n.vx *= .7f; n.vz *= .7f; } else n.y = ny;
    return hit;
}
static void throwNade(int owner, int kind, float x, float y, float z, float vx, float vy, float vz) {
    if (kind < 0 || kind > 2 || nades.size() > 24) return;
    nades.push_back({x, y, z, vx, vy, vz, kind == 2 ? 1.6f : 2.2f, owner, kind});
    if (!isClient && sock != INVALID_SOCKET) {
        NadeMsg msg = {MAGIC, PK_NADE, owner, kind, {x, y, z, vx, vy, vz}};
        for (int i = 1; i < MAXP; i++) if (hasPeer[i]) sendto(sock, (const char*)&msg, sizeof msg, 0, (const sockaddr*)&peers[i], sizeof peers[i]);
    }
}
static void damage(int from, int to, float dmg, int weapon);
static bool wallBetween(float ax, float ay, float az, float bx, float by, float bz);
static void explode(const Nade& n) {
    Player& self = m.p[me];
    const float eye = self.y + 1.6f, d = std::hypot(self.x - n.x, self.z - n.z);
    const bool seen = !wallBetween(n.x, n.y + .3f, n.z, self.x, eye, self.z);
    if (n.type == 0) {
        puff(n.x, n.y + .3f, n.z, 70, 11, 1, .6f, .12f, .12f, .7f, 9);
        puff(n.x, n.y + .3f, n.z, 40, 5, .25f, .24f, .23f, .25f, 1.3f, -1);
        SetSoundVolume(sndBoom, std::max(.15f, 1 - d / 45)); sfx(sndBoom);
        shakeT = std::max(shakeT, .6f * std::max(0.f, 1 - d / 18));
        if (!isClient) for (int i = 0; i < MAXP; i++) {
            Player& v = m.p[i]; if (!v.active || !v.alive) continue;
            float r = std::hypot(v.x - n.x, v.z - n.z);
            if (r < 6.5f && !wallBetween(n.x, n.y + .5f, n.z, v.x, v.y + 1.f, v.z) && n.owner >= 0) damage(n.owner, i, 150 * (1 - r / 7.f), WK_NADE);
        }
    } else if (n.type == 1) {
        smokes.push_back({n.x, n.y + 1.2f, n.z, 14}); SetSoundVolume(sndStep, 1); sfx(sndStep);
    } else {
        puff(n.x, n.y + .3f, n.z, 30, 9, 1, 1, .9f, .08f, .35f, 0);
        SetSoundVolume(sndBoom, std::max(.1f, .7f - d / 60)); sfx(sndBoom);
        const float facing = (std::sin(self.yaw) * (n.x - self.x) + std::cos(self.yaw) * (n.z - self.z)) / std::max(.1f, d);
        if (self.alive && seen && d < 28) flashed = std::max(flashed, (facing > .3f ? 3.f : 1.f) * (1 - d / 40));
        if (!isClient) for (int i = 0; i < MAXP; i++) if (m.p[i].bot && m.p[i].alive && std::hypot(m.p[i].x - n.x, m.p[i].z - n.z) < 20 && !wallBetween(n.x, n.y + .5f, n.z, m.p[i].x, m.p[i].y + 1.6f, m.p[i].z)) stunT[i] = 2.8f;
    }
}
static void updateWorldFx(float dt) {
    for (size_t i = 0; i < nades.size();) {
        Nade& n = nades[i];
        if (nadeStep(n, dt) && std::hypot(n.x - m.p[me].x, n.z - m.p[me].z) < 20) { SetSoundVolume(sndReload, .4f); sfx(sndReload); }
        if ((n.t -= dt) <= 0) { Nade copy = n; nades.erase(nades.begin() + i); explode(copy); } else i++;
    }
    for (auto& s : smokes) s.t -= dt;
    smokes.erase(std::remove_if(smokes.begin(), smokes.end(), [](const Smoke& s) { return s.t <= 0; }), smokes.end());
    for (auto& p : parts) { p.vy -= p.grav * dt; p.x += p.vx * dt; p.y += p.vy * dt; p.z += p.vz * dt; const float low = m.mode == M_BR ? brTerrain(p.x, p.z) + .03f : .03f; if (p.y < low) { p.y = low; p.vx = p.vz = 0; p.vy = 0; } p.life -= dt; }
    parts.erase(std::remove_if(parts.begin(), parts.end(), [](const Part3& p) { return p.life <= 0; }), parts.end());
    shakeT = std::max(0.f, shakeT - dt); flashed = std::max(0.f, flashed - dt); toastT -= dt;
}
// onde a bala bate numa parede ou no chao
static bool bulletImpact(float ox, float oy, float oz, float dx, float dy, float dz, float range, Vector3& out) {
    if (m.mode == M_BR) { const float t = brRay(ox, oy, oz, dx, dy, dz, range); if (t >= range) return false; out = {ox + dx * (t - .05f), oy + dy * (t - .05f), oz + dz * (t - .05f)}; return true; }
    for (float t = .3f; t < std::min(range, 60.f); t += .08f) {
        float x = ox + dx * t, y = oy + dy * t, z = oz + dz * t;
        if (y < 0 || y < cellH(x, z)) { out = {ox + dx * (t - .08f), std::max(.01f, oy + dy * (t - .08f)), oz + dz * (t - .08f)}; return true; }
    }
    return false;
}
// itens no chao (treino e upar armas): 2 de vida e 2 de colete
static Vector3 pickPos(int k) {
    static const int want[4][2] = {{3, 9}, {16, 10}, {9, 3}, {10, 16}};
    for (int r = 0; r < MS; r++) for (int j = want[k][1] - r; j <= want[k][1] + r; j++) for (int i = want[k][0] - r; i <= want[k][0] + r; i++)
        if (i > 0 && j > 0 && i < MS - 1 && j < MS - 1 && isFloor(MAPS[mapId][j][i])) return {(i + .5f) * CELL, 0, (j + .5f) * CELL};
    return {CELL * 2, 0, CELL * 2};
}
static void updatePickups(float dt) {
    for (int k = 0; k < 4; k++) {
        if ((pickT[k] -= dt) > 0) { m.picks &= (unsigned char)~(1 << k); continue; }
        m.picks |= (unsigned char)(1 << k);
        const Vector3 o = pickPos(k);
        for (int i = 0; i < MAXP; i++) {
            Player& p = m.p[i];
            if (!p.active || !p.alive || std::hypot(p.x - o.x, p.z - o.z) > 1.f) continue;
            if (k < 2 && p.hp < 100) p.hp = std::min(100.f, p.hp + 50); else if (k >= 2 && p.armor < 150) p.armor = std::min(150.f, p.armor + 50); else continue;
            pickT[k] = 15; m.picks &= (unsigned char)~(1 << k); break;
        }
    }
}
// ===================== EXTRAS: PLACAR, AVISOS E HUD =====================
struct Feed { std::string killer, victim, how; int team; bool head, mine; float t; int killerTag, victimTag; };
struct Num { float x, y, z, t; int v; bool head; };
struct Drop { float x, z, t; };
static std::vector<Feed> feed;
static std::vector<Num> nums;
static std::vector<Drop> drops;
static int seenKS[MAXP], seenDS[MAXP], roundKills[MAXP], streak = 0, multi = 0, lastKiller = -1, mvp = -1, seenRound = 0;
static float deadFor[MAXP], multiT = 0, hitAngle = 0, hitDirT = 0, medalT = 0, hitKill = 0, lastHead = 0;
static bool firstBlood = false, wasPlanted = false, wasDefused = false, synced = false;
static std::string medal;
static float camYaw = 0, camPitch = 0, camEX = 0, camEY = 0, camEZ = 0, camFov = 80;
static void giveMedal(const char* name, int bonus, int w) {
    medal = std::string(name) + "  +" + std::to_string(bonus) + " XP"; medalT = 2.2f; sv.xp[w] += bonus;
}
static void resetExtras() {
    feed.clear(); nums.clear(); drops.clear(); nades.clear(); smokes.clear(); parts.clear(); marks.clear();
    memset(roundKills, 0, sizeof roundKills); memset(deadFor, 0, sizeof deadFor); pingT = radarT = drawT = 0; deathInfo.clear();
    streak = multi = seenRound = 0; lastKiller = mvp = -1; multiT = hitDirT = medalT = hitKill = flashed = shakeT = 0; firstBlood = wasPlanted = wasDefused = synced = false;
}
// descobre quem eliminou quem comparando os contadores (serve para anfitriao e cliente)
static void watchMatch(float dt) {
    for (auto& f : feed) f.t -= dt;
    feed.erase(std::remove_if(feed.begin(), feed.end(), [](const Feed& f) { return f.t <= 0; }), feed.end());
    for (auto& n : nums) { n.t -= dt; n.y += dt * .9f; }
    nums.erase(std::remove_if(nums.begin(), nums.end(), [](const Num& n) { return n.t <= 0; }), nums.end());
    multiT -= dt; medalT -= dt; hitDirT -= dt; hitKill -= dt;
    if (!synced) { for (int i = 0; i < MAXP; i++) { seenKS[i] = m.p[i].killSeq; seenDS[i] = m.p[i].deaths; } synced = true; seenRound = m.round; return; }
    if (m.round != seenRound) { seenRound = m.round; memset(roundKills, 0, sizeof roundKills); firstBlood = false; mvp = -1; drops.clear(); marks.clear(); smokes.clear(); nades.clear(); }
    std::vector<int> dead;
    for (int i = 0; i < MAXP; i++) {
        const Player& p = m.p[i];
        if (p.deaths > seenDS[i]) { dead.push_back(i); deadFor[i] = 0; drops.push_back({p.x, p.z, 25}); }
        if (!p.alive) deadFor[i] += dt;
        seenDS[i] = p.deaths;
    }
    size_t next = 0;
    for (int i = 0; i < MAXP; i++) {
        const Player& a = m.p[i];
        if (a.killSeq <= seenKS[i]) { seenKS[i] = a.killSeq; continue; }
        seenKS[i] = a.killSeq; roundKills[i]++;
        const int v = next < dead.size() ? dead[next++] : -1; if (v < 0) continue;
        const int code = a.killWeapon, base = code & 63; const bool head = (code & WF_HEAD) != 0;
        const std::string how = base == WK_NADE ? "GRANADA" : base == WK_KNIFE ? (a.hold == 1 ? "SOCO" : "FACA") : base < NW ? WEAPONS[base].name : "?";
        feed.push_back({pname(i), pname(v), how, a.team, head, i == me || v == me, 6, ptag(i), ptag(v)});
        if (feed.size() > 6) feed.erase(feed.begin());
        const bool first = !firstBlood; firstBlood = true;
        if (v == me) { st.deaths++; streak = 0; lastKiller = i;
            deathName = pname(i); deathTag = ptag(i); deathInfo = " (" + how + ")  -  VIDA DELE " + std::to_string((int)a.hp); }
        if (i == me && v != me) {
            const int w = curW(), dist = (int)std::hypot(a.x - m.p[v].x, a.z - m.p[v].z);
            st.kills++; streak++; addAccountXp(head ? 150 : 100); hitKill = .35f; sfx(sndKill); st.longest = std::max(st.longest, dist); st.bestStreak = std::max(st.bestStreak, streak);
            sfx(sndDing); dailyAdd(0, 1); dailyAdd(5, streak, true);
            if (streak == 3) { grenades[0] = std::min(2, grenades[0] + 1); toast("3 SEGUIDAS: +1 GRANADA"); }
            if (streak == 5) { radarT = 12; toast("5 SEGUIDAS: RADAR REVELA INIMIGOS"); }
            if (streak == 7) { reserve = magSize(curW()) * 8; grenades[1] = grenades[2] = 1; toast("7 SEGUIDAS: MUNICAO CHEIA"); }
            if (head) { st.heads++; dailyAdd(1, 1); }
            if (base == WK_KNIFE) { st.knife++; dailyAdd(2, 1); }
            if (base == WK_NADE) { st.nade++; dailyAdd(3, 1); }
            multi = multiT > 0 ? multi + 1 : 1; multiT = 4.5f;
            if (multi >= 2) { st.multi++; giveMedal(multi == 2 ? "ABATE DUPLO" : multi == 3 ? "ABATE TRIPLO" : "MASSACRE", 60 * multi, w); }
            else if (streak == 3 || streak == 5 || streak == 10) giveMedal(streak == 3 ? "3 SEGUIDAS" : streak == 5 ? "DOMINANDO" : "IMPARAVEL", streak * 30, w);
            else if (v == lastKiller) { giveMedal("VINGANCA", 80, w); lastKiller = -1; }
            else if (dist >= 30) giveMedal("TIRO LONGO", 100, w);
            else if (first) giveMedal("PRIMEIRO ABATE", 80, w);
            else if (base == WK_KNIFE) giveMedal("NA FACA", 100, w);
            else if (head) giveMedal("NA CABECA", 50, w);
        }
    }
    if (m.buy && m.breakTimer > 0 && mvp < 0) for (int i = 0; i < MAXP; i++) if (m.p[i].active && (mvp < 0 || roundKills[i] > roundKills[mvp])) mvp = i;
    if (m.planted && !wasPlanted && canPlantTeam(m.p[me]) && std::hypot(m.p[me].x - m.bombX, m.p[me].z - m.bombZ) < 1.5f) { st.plants++; }
    if (m.defused && !wasDefused && m.p[me].team == 0 && m.p[me].alive && std::hypot(m.p[me].x - m.bombX, m.p[me].z - m.bombZ) < 2.f) { st.defuses++; }
    wasPlanted = m.planted; wasDefused = m.defused;
}
static bool toScreen(float x, float y, float z, float& sx, float& sy) {
    const float dx = x - camEX, dy = y - camEY, dz = z - camEZ, cy = std::cos(camYaw), s = std::sin(camYaw), cp = std::cos(camPitch), sp = std::sin(camPitch);
    const float fw = dx * s * cp + dy * sp + dz * cy * cp; if (fw < .2f) return false;
    const float right = -dx * cy + dz * s, up = -dx * s * sp + dy * cp - dz * cy * sp, f = (H / 2.f) / std::tan(camFov * 3.14159f / 360);
    sx = W / 2.f + right / fw * f; sy = H / 2.f - up / fw * f; return true;
}
static const float CROSS[6][3] = {{1,1,1},{.2f,1,.3f},{1,.25f,.2f},{.2f,.9f,1},{1,.9f,.2f},{1,.3f,.9f}};
static void drawCrosshair(float cx, float cy, float spread) {
    const float* c = CROSS[cfg.crossColor]; const float gap = cfg.crossGap + spread, len = (float)cfg.crossSize;
    color(c[0], c[1], c[2]);
    if (cfg.crossStyle == 0 || cfg.crossStyle == 3) { quad(cx - gap - len, cy - 1, len, 2); quad(cx + gap, cy - 1, len, 2); quad(cx - 1, cy - gap - len, 2, len); quad(cx - 1, cy + gap, 2, len); }
    if (cfg.crossStyle == 1 || cfg.crossStyle == 3) disc(cx, cy, 2.5f, 2.5f);
    if (cfg.crossStyle == 2) for (int i = 0; i < 40; i++) { float a = i * .157f; quad(cx + std::cos(a) * (gap + len) - 1, cy + std::sin(a) * (gap + len) - 1, 2, 2); }
    color(1, 1, 1);
}
static void drawExtrasHud() {
    const Player& p = m.p[me];
    const float cx = W / 2.f, cy = H / 2.f, t = (float)GetTime();
    float sx, sy;
    for (int i = 0; i < MAXP; i++) {   // nomes: aliados sempre, inimigo so na mira
        const Player& o = m.p[i];
        if (i == me || !o.active || !o.alive || (isBR() && (o.br == 0 || std::hypot(o.x - p.x, o.z - p.z) > 150)) || !toScreen(o.x, o.y + (o.crouch ? 1.45f : 2.1f), o.z, sx, sy)) continue;
        const bool ally = o.team == p.team;
        float bx, by; const bool aimed = toScreen(o.x, o.y + 1.f, o.z, bx, by) && std::fabs(bx - cx) < 26 && std::fabs(by - cy) < 70;
        if (!ally && !aimed) continue;
        if (wallBetween(camEX, camEY, camEZ, o.x, o.y + 1.3f, o.z) || smoked(camEX, camEY, camEZ, o.x, o.y + 1.3f, o.z)) continue;
        drawName(sx - nameW(pname(i), ptag(i), 1.5f) / 2, sy - 14, pname(i), ptag(i), 1.5f, ally ? .35f : 1.f, ally ? 1.f : .35f, .35f);
        color(0, 0, 0, .6f); quad(sx - 22, sy, 44, 4); color(ally ? .35f : 1.f, ally ? 1.f : .35f, .35f); quad(sx - 22, sy, 44 * std::max(0.f, o.hp) / 100, 4);
    }
    if (cfg.numbers) for (const auto& n : nums) if (toScreen(n.x, n.y, n.z, sx, sy)) { color(1, n.head ? .85f : 1, n.head ? .1f : 1, std::min(1.f, n.t * 2)); textC(sx, sy, std::to_string(n.v), n.head ? 3.f : 2.2f); }
    for (const auto& s : smokes) if (std::hypot(camEX - s.x, camEZ - s.z) < 2.2f) { color(.6f, .6f, .62f, .9f); quad(0, 0, (float)W, (float)H); }
    float fy = 55;   // quem eliminou quem
    for (const auto& f : feed) {
        const float px = 1.7f, gap = 9;   // "P3DRO (dev) matou FELIPE  [ARMA]"
        const std::string mid = "matou", how = "[" + f.how + (f.head ? " CABECA" : "") + "]";
        const float kw = nameW(f.killer, f.killerTag, px), vw = nameW(f.victim, f.victimTag, px), mw = textW(mid, px), hw = textW(how, 1.3f);
        color(0, 0, 0, f.mine ? .75f : .45f); quad(16, fy - 4, kw + mw + vw + hw + gap * 3 + 10, 20);
        float x = 21;
        drawName(x, fy, f.killer, f.killerTag, px, f.team ? 1.f : .45f, f.team ? .65f : .7f, f.team ? .2f : 1.f); x += kw + gap;
        color(.9f, .9f, .9f); text(x, fy, mid, px); x += mw + gap;
        drawName(x, fy, f.victim, f.victimTag, px, f.team ? .45f : 1.f, f.team ? .7f : .65f, f.team ? 1.f : .2f); x += vw + gap;
        color(.7f, .7f, .75f); text(x, fy + 2, how, 1.3f); fy += 24;
    }
    if (medalT > 0) { color(1, .82f, .2f, std::min(1.f, medalT)); textC(cx, H * .7f, medal, 3); }
    if (toastT > 0) { color(0, 0, 0, .7f); quad(cx - textW(toastText, 2) / 2 - 12, 128, textW(toastText, 2) + 24, 30); color(.5f, 1, .6f); textC(cx, 136, toastText, 2); }
    if (hitDirT > 0) {   // de onde veio o tiro
        const float rel = hitAngle - p.yaw, px = cx - std::sin(rel) * 120, py = cy - std::cos(rel) * 120;
        color(1, .1f, .05f, std::min(1.f, hitDirT)); disc(px, py, 11, 11); color(1, .6f, .5f, std::min(1.f, hitDirT)); disc(cx - std::sin(rel) * 138, cy - std::cos(rel) * 138, 5, 5);
    }
    for (const auto& n : nades) if (n.type == 0 && std::hypot(n.x - p.x, n.z - p.z) < 9) { color(1, .2f, .1f); textC(cx, cy + 135, "! GRANADA !", 2.5f); break; }
    if (p.alive && p.hp < 30) { const float a = .18f + .12f * std::sin(t * 6); color(.7f, 0, 0, a); quad(0, 0, (float)W, 24); quad(0, H - 24.f, (float)W, 24); quad(0, 24, 24, H - 48.f); quad(W - 24.f, 24, 24, H - 48.f); }
    if (cfg.compass) {
        const char* dirs[8] = {"N", "NE", "L", "SE", "S", "SO", "O", "NO"};
        const float cpy = touchUI ? 82.f : H - 30.f;
        color(0, 0, 0, .45f); quad(cx - 150, cpy, 300, 22);
        for (int i = 0; i < 8; i++) {
            float d = std::remainder(3.14159f - i * .785398f - p.yaw, 6.28318f);
            if (std::fabs(d) < 1.35f) { color(i == 0 ? 1.f : .9f, i == 0 ? .45f : .9f, i == 0 ? .2f : .9f); textC(cx - d * 105, cpy + 4, dirs[i], 1.7f); }
        }
        color(1, .7f, .2f); quad(cx - 1, cpy - 4, 2, 6);
    }
    // municao em barras, recarga, folego, granadas
    const int cw = curW(), size = magSize(cw);
    color(1, .8f, .3f); for (int i = 0; i < std::min(ammo, 100) && !touchUI; i++) quad(W - 268.f - i % 50 * 5.f, H - 14.f - i / 50 * 9.f, 3, 7);
    color(.8f, .85f, .9f); if (!touchUI) text(W - 120.f, H - 54.f, "/" + std::to_string(reserve), 2);
    if (reloadT > 0 && reloadDur > 0) { color(.2f, .2f, .2f); quad(cx - 60, cy + 42, 120, 6); color(1, .75f, .2f); quad(cx - 60, cy + 42, 120 * (1 - reloadT / reloadDur), 6); }
    if (stamina < .99f) { const float sy = touchUI ? H - 170.f : H - 64.f; color(1, 1, 1); textC(cx, sy, "SPRINT TATICO", 1.5f); color(.2f, .2f, .2f, .8f); quad(cx - 70, sy + 18, 140, 5); color(1.f, stamina < .25f ? .35f : .85f, .25f); quad(cx - 70, sy + 18, 140 * stamina, 5); }
    color(.9f, .95f, 1); if (!touchUI) text(30, H - 130.f, "G FRAG " + std::to_string(grenades[0]) + "   Q FUMACA " + std::to_string(grenades[1]) + "   F LUZ " + std::to_string(grenades[2]) + "   V FACA", 1.6f);
    if (cfg.fps) { color(.6f, 1, .6f); text(W - 110.f, 15, "FPS " + std::to_string(GetFPS()), 1.8f); }
    if (m.buy && m.breakTimer > 0 && mvp >= 0 && roundKills[mvp] > 0) { const std::string a = "DESTAQUE: ", b = " (" + std::to_string(roundKills[mvp]) + ")"; const float aw = textW(a, 2.5f) + 3, nw = nameW(pname(mvp), ptag(mvp), 2.5f) + 3, x = cx - (aw + nw + textW(b, 2.5f)) / 2;
        color(1, 1, 1); text(x, H * .3f + 90, a, 2.5f); drawName(x + aw, H * .3f + 90, pname(mvp), ptag(mvp), 2.5f); text(x + aw + nw, H * .3f + 90, b, 2.5f); }
    if (cfg.rain) { color(.65f, .75f, .9f, .35f); for (int i = 0; i < 140; i++) { float x = std::fmod(i * 97.f + t * 90, (float)W), y = std::fmod(i * 53.f + t * (700 + i % 7 * 60), (float)H); quad(x, y, 1.5f, 14 + i % 3 * 5); } }
    if (flashed > 0) { color(1, 1, 1, std::min(1.f, flashed)); quad(0, 0, (float)W, (float)H); }
    if (keys[K_TAB]) {   // placar completo
        const float x = cx - 340, y = 90;
        color(0, 0, 0, .85f); quad(x, y, 680, 60 + 30.f * 14);
        color(1, .65f, .2f); text(x + 20, y + 14, std::string("PLACAR  /  ") + (isBR() ? "BATTLE ROYALE" : MAPNAMES[mapId]), 2.5f);
        color(.7f, .75f, .8f); text(x + 20, y + 48, "NOME", 1.8f); text(x + 300, y + 48, "K", 1.8f); text(x + 360, y + 48, "D", 1.8f); text(x + 420, y + 48, "ARMA", 1.8f); if (m.buy) text(x + 590, y + 48, "$", 1.8f);
        float ry = y + 76;
        for (int team = 0; team < (isBR() ? 1 : 2); team++) {
            std::vector<int> ids; for (int i = 0; i < MAXP; i++) if (m.p[i].active && (isBR() || m.p[i].team == team)) ids.push_back(i);
            std::sort(ids.begin(), ids.end(), [](int a, int b) { return m.p[a].kills > m.p[b].kills; });
            if (isBR() && ids.size() > 13) { const bool mine = std::find(ids.begin(), ids.begin() + 13, me) != ids.begin() + 13; ids.resize(13); if (!mine) ids.back() = me; }
            for (int i : ids) {
                const Player& o = m.p[i];
                if (i == me) { color(1, 1, 1, .12f); quad(x + 8, ry - 5, 664, 26); }
                const float dim = o.alive ? 1.f : .45f;
                color((team ? 1.f : .45f) * dim, (team ? .65f : .7f) * dim, (team ? .2f : 1.f) * dim);
                drawName(x + 20, ry, pname(i), ptag(i), 1.8f); text(x + 300, ry, std::to_string(o.kills), 1.8f); text(x + 360, ry, std::to_string(o.deaths), 1.8f);
                if (o.weapon >= 0 && o.weapon < NW) text(x + 420, ry, WEAPONS[o.weapon].name, 1.6f);
                if (m.buy && team == p.team) text(x + 590, ry, std::to_string(o.money), 1.6f);
                ry += 28;
            }
            ry += 8;
        }
    }
    color(1, 1, 1);
}
static void resetLocal() {
    m.p[me].profileId = profileId; m.p[me].tag = (unsigned char)myTag;
    std::snprintf(m.p[me].nickname, sizeof m.p[me].nickname, "%s", nick.c_str());
    m.p[me].weaponCamo = sv.camo[sv.weapon];
    for (int a = 0; a < NSLOT; ++a) m.p[me].weaponAtt[a] = sv.att[sv.weapon][a];
    for (int c = 0; c < 6; ++c) m.p[me].cosmetics[c] = (signed char)sv.equippedCosmetics[c];
    cd = reloadT = ads = kick = shotBloom = 0; resetMove(); hitMark = brokeMsg = killMsg = flashT = 0;
    seenSeq = -1; seenKill = seenBreak = 0; ammo = magSize(sv.weapon); lastW = spec = -1; hurtT = upMsg = beepT = stepT = 0; seenBoom = 0; headT = healT = 0; lastLife = 250; tracers.clear(); hudHidden = false; curSlot = 0; slotWp[0] = slotWp[1] = -1; stimT = uavT = 0; resetExtras(); restock(); memset(seenShot, 0, sizeof seenShot);
}
// ===================== BATTLE ROYALE: SEU SOLDADO (aviao, queda livre, paraquedas e loot) =====================
static float brChuteT = 0, brIntroSeen = 0;
static bool brMapOpen = false;
static const char* brLootName(const BLoot& l) {
    static const char* N[11] = {"", "PLACAS DE COLETE", "KIT MEDICO", "MUNICAO", "GRANADA", "FUMACA", "GRANADA DE LUZ", "ADRENALINA (X)", "AUTO-REANIMACAO", "VANT (U)", "MOCHILA DE PLACAS"};
    return l.type == BL_GUN ? WEAPONS[l.weapon].name : N[l.type <= BL_BAG ? l.type : 0];
}
static void brAirLocal(float dt, bool input) {
    Player& p = m.p[me];
    const float look = .0022f * sv.sens;
    float px, pz, pyaw; brPlanePos(m.br.t, px, pz, pyaw);
    if (input) { p.yaw -= mouseDX * look; p.pitch = std::max(-1.45f, std::min(.7f, p.pitch - mouseDY * look * (cfg.invertY ? -1 : 1))); }
    if (p.br == 0) {
        p.x = px; p.z = pz; p.y = BR_ALT; velX = velZ = velY = 0;
        if (brIntroSeen == 0 && m.br.t >= BR_INTRO) { p.yaw = pyaw; p.pitch = -.28f; brIntroSeen = 1; }
        const bool forced = brPlaneAlong(m.br.t) > 200 && !brOverIsland(px, pz);
        if (m.br.t > BR_INTRO + 1 && ((input && (pressed['F'] || pressed[' ']) && brOverIsland(px, pz)) || forced)) {
            p.br = 1; p.y = BR_ALT - 6; velX = std::sin(pyaw) * 30; velZ = std::cos(pyaw) * 30; velY = -8; brChuteT = 0; sfx(sndSlide);
        }
        return;
    }
    const float f = input ? (float)keys['W'] - keys['S'] : 0.f, s = input ? (float)keys['D'] - keys['A'] : 0.f;
    const float sy = std::sin(p.yaw), cy = std::cos(p.yaw), ground = brTerrain(p.x, p.z), h = p.y - ground;
    float mx = sy * f - cy * s, mz = cy * f + sy * s; const float len = std::hypot(mx, mz); if (len > 0) { mx /= len; mz /= len; }
    if (p.br == 1) {
        const bool dive = f > 0 && p.pitch < -.55f;   // olhando para baixo + W: mergulho
        const float sp = dive ? 20.f : 36.f, fall = dive ? 62.f : 42.f;
        approach(velX, velZ, mx * sp, mz * sp, 26 * dt); velY += (-fall - velY) * std::min(1.f, dt * 1.8f);
        if ((input && (pressed['F'] || pressed[' ']) && h < BR_ALT - 25) || h < 70) { p.br = 2; brChuteT = 0; SetSoundVolume(sndStep, 1); sfx(sndVelcro); shakeT = .35f; }
    } else {
        brChuteT += dt;
        const float sp = f > 0 ? 23.f : f < 0 ? 7.f : 15.f, fall = f > 0 ? 12.f : f < 0 ? 5.5f : 8.f;
        const float ax = f < 0 ? sy : (len > 0 ? mx : sy), az = f < 0 ? cy : (len > 0 ? mz : cy);
        approach(velX, velZ, ax * sp, az * sp, 18 * dt); velY += (-fall - velY) * std::min(1.f, dt * 4);
        if (input && pressed['C'] && h > 40) { p.br = 1; sfx(sndKnife); }   // corta o paraquedas
    }
    const float nx = p.x + velX * dt, nz = p.z + velZ * dt;
    if (!brBlocked(nx, p.z, p.y, 1.8f, .4f)) p.x = nx; else velX = 0;
    if (!brBlocked(p.x, nz, p.y, 1.8f, .4f)) p.z = nz; else velZ = 0;
    const float floor = brFloor(p.x, p.z, p.y, .35f);
    p.y += velY * dt;
    if (p.y <= floor) {
        p.y = floor; p.br = 3; velY = 0; velX *= .35f; velZ *= .35f; landDip = 1; p.pitch = 0;
        puff(p.x, p.y + .05f, p.z, 24, 3.5f, .65f, .58f, .46f, .1f, .6f, 2); SetSoundVolume(sndStep, 1); sfx(sndStep);
    }
}
static void brPickupLocal(float dt) {   // chamado quando voce esta no chao
    Player& p = m.p[me];
    static float ask = 0; ask -= dt;
    brNear = brNearestLoot(p.x, p.y, p.z, 2.4f, BL_GUN);
    auto take = [&](int i) {
        if (isClient) { Packet k = {MAGIC, PK_LOOT, me, i, 0, sv.country, 0, p}; sendTo(k, hostAddr); return true; }
        return brTake(me, i);
    };
    if (brNear >= 0 && pressed['E']) {
        const int w = brLoot[brNear].weapon;
        take(brNear);
        if (w == curW() || w == p.weapon2) reserve += magSize(w) * 2;
        giveGun(p, w); p.hold = 0; reloadT = 0; drawT = .35f; inspectT = 0; sfx(sndReload); toast(std::string("PEGOU ") + WEAPONS[w].name);
        if (isClient) m.br.looted[brNear >> 3] |= (unsigned char)(1 << (brNear & 7));
        brNear = -1; pressed['E'] = false;
    }
    if (ask > 0) return;   // municao, placa e kit entram sozinhos
    for (int type : {BL_PLATE, BL_KIT, BL_AMMO, BL_NADE, BL_SMOKE, BL_FLASH, BL_STIM, BL_REVIVE, BL_UAV, BL_BAG}) {
        const int i = brNearestLoot(p.x, p.y, p.z, 1.6f, type); if (i < 0) continue;
        if ((type == BL_PLATE && p.plates >= plateCap(p)) || (type == BL_KIT && p.kits >= 5) || (type == BL_AMMO && reserve >= magSize(curW()) * 8)) continue;
        if ((type == BL_STIM && p.stim >= 3) || (type == BL_REVIVE && p.revive) || (type == BL_UAV && p.uav >= 2) || (type == BL_BAG && p.bag)) continue;
        if (type >= BL_NADE && type <= BL_FLASH && grenades[type - BL_NADE] >= 3) continue;
        if (take(i)) { ask = .3f; if (type == BL_AMMO) reserve += magSize(curW()) * 2; if (type >= BL_NADE && type <= BL_FLASH) grenades[type - BL_NADE]++; toast(std::string("+ ") + brLootName(brLoot[i])); sfx(sndDing); }
    }
}
static const float VAULT_TIME = .55f;
static bool vaulting = false;
static float vaultTop = 0;
// procura uma janela ou mureta na frente: algo barra o caminho, mas da para passar por cima abaixado
static bool brVaultFind(float x, float y, float z, float dx, float dz, Vector3& to, float& top) {
    float wall = -1;
    for (float d = .25f; d <= 1.4f; d += .15f) if (brBlocked(x + dx * d, z + dz * d, y, 1.75f, .3f)) { wall = d; break; }
    if (wall < 0) return false;
    for (float lift = .35f; lift <= 1.65f; lift += .1f) {
        for (float d = .2f; d <= wall + 2.1f; d += .15f) {
            const float px = x + dx * d, pz = z + dz * d;
            if (brBlocked(px, pz, y + lift, 1.0f, .26f, .02f)) break;
            if (d < wall + 1.0f) continue;
            const float floor = brFloor(px, pz, y + lift, .3f);
            if (brBlocked(px, pz, floor, 1.15f, .3f, .1f)) continue;
            to = {px, floor, pz}; top = y + lift; return true;
        }
    }
    return false;
}
static void updateLocal(float dt, bool input) {
    Player& p = m.p[me];
    const bool fresh = p.spawnSeq != seenSeq;
    if (fresh) {
        resetMove(); healT = 0; lastLife = 250; spec = -1; p.hold = 0; stimT = uavT = 0; slotWp[0] = slotWp[1] = -1;
        if (isBR()) { p.weapon = PISTOL; p.weapon2 = -1; p.slot = 0; brPlace = 0; brIntroSeen = 0; }
        else if (!m.buy) { p.weapon = sv.weapon; p.weapon2 = optWeapon2 != sv.weapon ? optWeapon2 : PISTOL; p.slot = 0; }
    }
    if (input && p.alive && healT <= 0) {   // 1 e 2: as duas armas; 3: faca (ou so as maos); roda troca
        int want = pressed['1'] ? 0 : pressed['2'] ? 1 : -1;
        if (want < 0 && wheel != 0 && drawT <= 0 && p.weapon2 >= 0) want = p.slot ^ 1;
        if (want >= 0) {
            if (want != p.slot) {
                if (p.weapon2 >= 0) { std::swap(p.weapon, p.weapon2); p.slot = (unsigned char)want; p.hold = 0; drawT = .35f; reloadT = 0; inspectT = 0; aimKind = -1;
                    if (m.buy && isClient) { swapAsked = GetTime() + .6; Packet k = {MAGIC, PK_USE, me, 3, want, sv.country, 0, p}; sendTo(k, hostAddr); } }
                else toast("SEM SEGUNDA ARMA");
            } else if (p.hold) { p.hold = 0; drawT = .35f; }
        }
        if (pressed['3']) {
            const unsigned char h = (optKnives >> optKnifeSkin & 1) ? (unsigned char)(2 + optKnifeSkin) : 1;
            if (p.hold != h) { p.hold = h; drawT = .3f; reloadT = 0; inspectT = 0; aimKind = -1; sfx(sndKnife); }
        }
    }
    const int cw = curW();
    if (fresh || cw != lastW || p.slot != curSlot) {
        if (cw != lastW) shotBloom = 0;
        if (!fresh && lastW >= 0) { slotAmmo[curSlot] = ammo; slotRes[curSlot] = reserve; slotWp[curSlot] = lastW; }
        seenSeq = p.spawnSeq; lastW = cw; reloadT = 0; curSlot = p.slot & 1;
        if (fresh) { ammo = magSize(cw); restock(); if (isBR()) { grenades[1] = grenades[2] = 0; } }
        else if (slotWp[curSlot] == cw) { ammo = slotAmmo[curSlot]; reserve = slotRes[curSlot]; }
        else if (slotWp[curSlot ^ 1] == cw) { ammo = slotAmmo[curSlot ^ 1]; reserve = slotRes[curSlot ^ 1]; }
        else { ammo = magSize(cw); reserve = magSize(cw) * (isBR() ? 3 : m.buy ? 4 : 8); }
    }
    // tela vermelha a cada tiro recebido
    float life = p.hp + p.armor;
    if (life < lastLife) { hurtT = 0.45f; if (cfg.shake) shakeT = std::max(shakeT, .18f); }
    lastLife = life; hurtT -= dt; upMsg -= dt; headT -= dt;
    // rastro dos tiros dos outros
    for (int i = 0; i < MAXP; i++) {
        const Player& o = m.p[i];
        if (o.shotSeq == seenShot[i]) continue;
        seenShot[i] = o.shotSeq;
        if (i == me || !o.active || o.shotSeq == 0) continue;
        shotAge[i] = 3;
        tracers.push_back({o.x + std::sin(o.yaw) * .7f, o.y + (o.crouch ? .8f : 1.2f), o.z + std::cos(o.yaw) * .7f, o.sx, o.sy, o.sz, 0.12f});
        if (o.team != p.team && std::hypot(o.sx - p.x, o.sz - p.z) < 1.8f) { hitAngle = std::atan2(o.x - p.x, o.z - p.z); hitDirT = 1.2f; }
        if (std::hypot(o.sx - p.x, o.sz - p.z) > 1.f) puff(o.sx, std::max(.05f, o.sy), o.sz, 3, 2.5f, 1, .8f, .3f, .03f, .2f, 8);
        float d = std::hypot(o.x - p.x, o.z - p.z);
        SetSoundVolume(sndEnemy, std::max(.1f, 1 - d / 50)); sfx(sndEnemy);
    }
    for (auto& tc : tracers) tc.t -= dt;
    tracers.erase(std::remove_if(tracers.begin(), tracers.end(), [](const Tracer& a) { return a.t <= 0; }), tracers.end());
    // bomba: bipe cada vez mais rapido e explosao
    if (m.planted && m.breakTimer <= 0 && (beepT -= dt) <= 0) { beepT = std::max(.12f, m.bombT / 30); sfx(sndBeep); }
    if (m.exploded && !seenBoom) sfx(sndBoom);
    seenBoom = m.exploded;
    // passos dos inimigos que estao perto
    if ((stepT -= dt) <= 0) {
        stepT = .36f;
        static float ox[MAXP], oz[MAXP];
        float best = 18;
        for (int i = 0; i < MAXP; i++) {
            const Player& o = m.p[i];
            if (i != me && o.active && o.alive && o.team != p.team && std::hypot(o.x - ox[i], o.z - oz[i]) > .5f) best = std::min(best, std::hypot(o.x - p.x, o.z - p.z));
            ox[i] = o.x; oz[i] = o.z;
        }
        if (best < 18) { SetSoundVolume(sndStep, 1 - best / 18); sfx(sndStep); }
    }
    // espectador: escolhe um colega vivo
    if (!p.alive && (m.buy || isBR())) {
        bool next = input && (pressed[K_LMB] || pressed[' ']);
        if (spec < 0 || !m.p[spec].alive || next) {
            int from = spec < 0 ? me : spec; spec = -1;
            for (int k = 1; k <= MAXP && spec < 0; k++) { int i = (from + k) % MAXP; if (i != me && m.p[i].active && m.p[i].alive && (isBR() || m.p[i].team == p.team)) spec = i; }
        }
    } else spec = -1;
    if (p.killSeq != seenKill) {   // experiencia e camuflagens por eliminacao
        seenKill = p.killSeq; int w = p.killWeapon & 63, before = 0;
        if (w >= NW) w = curW(); before = level(w);
        sv.kills[w]++; sv.xp[w] += m.mode == M_ARMS ? 400 : 150; if (m.mode == M_RANKED) sv.rank += 20;
        killMsg = 1.5f; if (level(w) > before) { upMsg = 2.5f; sfx(sndJingle); }
        writeSave();
    }
    if (p.breaks != seenBreak) { seenBreak = p.breaks; brokeMsg = 2.0f; sfx(sndBreak); }
    if (isBR()) {
        if (isClient && m.br.wait <= 0) m.br.t += dt;
        if (input && pressed['M']) brMapOpen = !brMapOpen;
        if (!p.alive && brPlace == 0) brPlace = p.br > 0 || m.br.t > BR_INTRO + 12 ? brAliveTeams() + 1 : 0;
        if (p.alive && p.br < 3) { p.use = p.plating = p.crouch = 0; plateT = healT = 0; ads = 0; brNear = -1; brAirLocal(dt, input); return; }
    }
    drawT -= dt; pingT -= dt; radarT -= dt; cd -= dt; hitMark -= dt; brokeMsg -= dt; killMsg -= dt; flashT -= dt; kick = std::max(0.f, kick - dt * 8); fovPunch = std::max(0.f, fovPunch - dt * 7); rollPunch -= rollPunch * std::min(1.f, dt * 12);
    shotBloom = std::max(0.f, shotBloom - dt * (ads > .5f ? 1.65f : 1.25f));
    p.use = 0; p.plating = 0;
    if (!p.alive || m.winner >= 0 || m.breakTimer > 0) healT = plateT = 0;
    if (!p.alive || !input || m.winner >= 0 || m.breakTimer > 0) return;
    const Weapon& w = WEAPONS[cw];
    const int* at = sv.att[cw];
    const float look = 0.0025f * sv.sens * (1 - ads * (1 - cfg.adsSens / 10.f));
    p.yaw -= mouseDX * look;
    p.pitch = std::max(-1.5f, std::min(1.5f, p.pitch - mouseDY * look * (cfg.invertY ? -1 : 1)));

    // recuo: sobe em poucos quadros e, parando de atirar, a mira volta sozinha (o mouse compensa antes)
    if (mouseDY * (cfg.invertY ? -1 : 1) > 0) recReturn = std::max(0.f, recReturn - mouseDY * (cfg.invertY ? -1 : 1) * look);
    {
        const float k = std::min(1.f, dt * 30), dp = recPendP * k, dyw = recPendY * k;
        p.pitch = std::min(1.5f, p.pitch + dp); p.yaw += dyw; recPendP -= dp; recPendY -= dyw; recReturn += dp * .62f;
        sinceShot += dt;
        if (sinceShot > w.delay + .07f) {
            const float back = std::min(recReturn, std::max(recReturn * 9.f * dt, .03f * dt));
            p.pitch -= back; recReturn -= back;
        }
        if (sinceShot > std::max(.22f, w.delay * 1.5f)) shotIdx = 0;
    }

    float f = (float)keys['W'] - keys['S'], s = (float)keys['D'] - keys['A'];
    float sy = std::sin(p.yaw), cy = std::cos(p.yaw);
    p.use = keys['E'] && (canPlant(p) || canDefuse(p));
    if (p.use) f = s = 0;
    if (isBR()) brPickupLocal(dt);
    stimT -= dt; uavT -= dt;
    if (isBR()) {
        auto use = [&](int what) { if (isClient) { Packet k = {MAGIC, PK_USE, me, what, 0, sv.country, 0, p}; sendTo(k, hostAddr); } else useGear(me, what); };
        if (pressed['X'] && p.stim > 0 && stimT <= 0) { stimT = 8; use(1); if (isClient) p.stim--; stamina = 1; toast("ADRENALINA"); sfx(sndVelcro); }
        if (pressed['U'] && p.uav > 0 && uavT <= 0) { uavT = 25; use(2); if (isClient) p.uav--; toast("VANT NO AR: INIMIGOS NO MAPA"); sfx(sndDing); }
        static int hadRevive = 0; if (hadRevive && !p.revive && !fresh) { toast("REANIMADO!"); hurtT = .8f; } hadRevive = p.revive;
    }
    // E fora da bomba: usa o kit medico
    if (pressed['E'] && !canPlant(p) && !canDefuse(p) && healT <= 0 && plateT <= 0 && p.kits > 0 && p.hp < 100) { healT = HEAL_TIME; reloadT = 0; sfx(sndReload); }
    if (healT > 0) {
        float before = healT; healT -= dt;
        if ((int)(before * 2) != (int)(healT * 2)) sfx(sndStep);
        if (healT <= 0) {
            healT = 0;
            if (isClient) { Packet k = {MAGIC, PK_HEAL, me, 0, 0, sv.country, 0, p}; sendTo(k, hostAddr); }
            else heal(me);
        }
    }
    // tecla 4: coloca placa de colete (segurando, coloca uma atras da outra)
    auto startPlate = [&]() { plateT = PLATE_TIME; reloadT = 0; inspectT = 0; tacSprint = false; sfx(sndVelcro); };
    if (plateT > 0 && (pressed[K_LMB] || pressed['V'] || pressed['R'] || pressed['G'] || pressed['Q'] || pressed['F'] || pressed['1'] || pressed['2'] || pressed['E'])) plateT = 0;
    if (pressed['4'] && plateT <= 0 && healT <= 0 && knifeT <= 0 && p.plates > 0 && p.armor < 150) startPlate();
    if (plateT > 0) {
        const float before = plateT; plateT -= dt;
        if (before > PLATE_TIME * .34f && plateT <= PLATE_TIME * .34f) sfx(sndPlate);   // a placa encaixa
        if (before > PLATE_TIME * .1f && plateT <= PLATE_TIME * .1f) { SetSoundVolume(sndStep, 1); sfx(sndStep); }   // tapa no colete
        if (plateT <= 0) {
            plateT = 0;
            const bool more = keys['4'] && p.plates > 1 && p.armor < 100;
            if (isClient) { Packet k = {MAGIC, PK_PLATE, me, 0, 0, sv.country, 0, p}; sendTo(k, hostAddr); }
            else addPlate(me);
            if (more) startPlate();
        }
    }
    p.plating = plateT > 0;
    float mx = sy * f - cy * s, mz = cy * f + sy * s, len = std::hypot(mx, mz);
    if (len > 0) { mx /= len; mz /= len; }
    bool grounded = p.y <= (isBR() ? brFloor(p.x, p.z, p.y, .3f) + .06f : groundH(p.x, p.z, 0.3f) + 0.01f);
    const bool crouchTap = pressed[K_CTRL] || pressed['C'];
    if (cfg.crouchToggle && crouchTap) crouchOn = !crouchOn;
    if (pressed[' '] || (keys[K_SHIFT] && f > 0)) crouchOn = false;
    bool crouchKey = cfg.crouchToggle ? crouchOn : (keys[K_CTRL] || keys['C']);
    if (cfg.adsToggle && pressed[K_RMB]) adsOn = !adsOn;
    const bool aimKey = !p.hold && (cfg.adsToggle ? adsOn : keys[K_RMB]);
    float hspeed = std::hypot(velX, velZ);
    slideCd -= dt;
    // classe da arma: quanto demora para sair da corrida e para mirar
    const int gc = CAT_OF[cw];
    static const float SPRINT_OUT[7] = {.16f, .17f, .12f, .17f, .28f, .24f, .08f};
    const Mods md = modsFor(cw, at);
    // deslizar: C / CTRL correndo. Apertar de novo (ou pular) cancela e devolve o sprint tatico
    if (crouchTap && grounded && slideT <= 0 && slideCd <= 0 && hspeed > 5.4f) {
        slideT = .95f; slideAge = 0; slideSpeed = std::max(hspeed, 7.f) + 3.6f; slideX = velX / hspeed; slideZ = velZ / hspeed;
        sfx(sndSlide); tacSprint = false; rollPunch = -1.2f;
        puff(p.x, p.y + .08f, p.z, 16, 3.f, .62f, .57f, .48f, .08f, .5f, -.3f);
    } else if (crouchTap && slideT > 0 && slideAge > .12f) { slideT = 0; slideCd = .12f; stamina = 1; }
    shiftTapT -= dt;
    if (pressed[K_SHIFT]) {   // dois toques no SHIFT: sprint tatico
        if (shiftTapT > 0 && stamina > .15f) { tacSprint = true; SetSoundVolume(sndStep, 1); sfx(sndStep); }
        shiftTapT = .35f;
    }
    const bool was = sprinting, wasTac = was && tacSprint;
    sprinting = healT <= 0 && plateT <= 0 && keys[K_SHIFT] && f > 0 && !crouchKey && !aimKey && !keys[K_LMB] && slideT <= 0 && knifeT <= 0;
    if (pressed['V']) sprinting = false;
    if (tacSprint && (stamina <= 0 || (!sprinting && shiftTapT <= 0) || aimKey || keys[K_LMB] || slideT > 0)) tacSprint = false;
    const bool tac = sprinting && tacSprint;
    if (was && !sprinting)   // tempo para baixar a arma (deslizando e bem mais rapido)
        sprintOut = slideT > 0 ? .07f : (SPRINT_OUT[gc] + (wasTac ? .09f : 0.f)) * md.sprint;
    sprintOut = sprinting ? 0 : std::max(0.f, sprintOut - dt);
    if (sprinting) adsOn = false;
    stamina = std::max(0.f, std::min(1.f, stamina + (tac ? -dt / 3.2f : dt / 4.5f)));   // medidor do sprint tatico
    exhausted = false;
    p.crouch = crouchKey || slideT > 0;
    float speed = tac ? 9.0f : sprinting ? 7.3f : p.crouch ? 2.4f : aimKey ? 3.0f : 4.8f;
    speed *= p.hold ? 1.12f : md.move * weightSpeed(cw);   // pecas e peso da arma
    if (stimT > 0) speed *= 1.3f;
    if (isBR() && p.y < -.3f) speed *= .6f;   // na agua
    if (f < 0) speed *= .8f;   // de costas e mais lento
    if (healT > 0) speed = std::min(speed, 2.6f);
    if (plateT > 0) speed = std::min(speed, 3.6f);
    if (slideT > 0) {
        slideT -= dt; slideAge += dt; slideSpeed -= (2.5f + 13.f * slideAge) * dt;   // arranca forte e vai freando
        approach(slideX, slideZ, mx, mz, len > 0 ? .5f * dt : 0);   // vira um pouco
        float n = std::hypot(slideX, slideZ); if (n > 0) { slideX /= n; slideZ /= n; }
        velX = slideX * slideSpeed; velZ = slideZ * slideSpeed;
        if (slideSpeed < 3.0f || slideT <= 0) { slideT = 0; slideCd = .25f; }
    } else if (grounded) approach(velX, velZ, mx * speed, mz * speed, (len > 0 ? (sprinting ? 30.f : 46.f) : 40.f) * dt);
    else if (len > 0) approach(velX, velZ, mx * std::max(speed, hspeed), mz * std::max(speed, hspeed), 7.f * dt);   // pouco controle no ar

    // escalar caixas: espaco de frente para elas
    if (pressed[' '] && grounded && mantleT <= 0 && !isBR() && !(m.buy && m.freeze > 0) && p.y < .5f) {
        float tx = p.x + sy * 1.0f, tz = p.z + cy * 1.0f;
        if (std::fabs(groundH(tx, tz, 0.3f) - 1.1f) < .05f) {
            mantleT = MANTLE_TIME; mantleFrom = {p.x, p.y, p.z}; mantleTo = {tx, 1.1f, tz};
            slideT = 0; velX = velZ = velY = 0; SetSoundVolume(sndStep, 1); sfx(sndStep);
        }
    }
    // battle royale: pular por janelas e muretas (espaco de frente para elas)
    if (pressed[' '] && grounded && mantleT <= 0 && isBR() && brVaultFind(p.x, p.y, p.z, sy, cy, mantleTo, vaultTop)) {
        mantleT = VAULT_TIME; vaulting = true; mantleFrom = {p.x, p.y, p.z}; slideT = 0; velX = velZ = velY = 0; pressed[' '] = false; SetSoundVolume(sndStep, 1); sfx(sndVelcro);
    }
    coyote = grounded && velY <= 0 ? .1f : coyote - dt;
    jumpBuf = pressed[' '] ? .12f : jumpBuf - dt;
    if (mantleT > 0) {
        jumpBuf = coyote = 0;
        mantleT = std::max(0.f, mantleT - dt);
        if (vaulting) {   // sobe no peitoril, atravessa abaixado e desce do outro lado
            const float k = 1 - mantleT / VAULT_TIME, up = std::min(1.f, k / .3f), fw = std::max(0.f, std::min(1.f, (k - .25f) / .65f));
            p.y = mantleFrom.y + (vaultTop - mantleFrom.y) * up;
            p.x = mantleFrom.x + (mantleTo.x - mantleFrom.x) * fw; p.z = mantleFrom.z + (mantleTo.z - mantleFrom.z) * fw;
            p.crouch = 1;
            if (mantleT <= 0) { vaulting = false; if (mantleTo.y > p.y - .6f) p.y = mantleTo.y; landDip = .5f; }
        } else {
        float k = 1 - mantleT / MANTLE_TIME, up = std::min(1.f, k * 1.7f), fw = std::max(0.f, (k - .35f) / .65f);
        p.x = mantleFrom.x + (mantleTo.x - mantleFrom.x) * fw; p.z = mantleFrom.z + (mantleTo.z - mantleFrom.z) * fw;
        p.y = mantleFrom.y + (mantleTo.y - mantleFrom.y) * up;
        }
    } else {
        if (jumpBuf > 0 && coyote > 0) {   // pular (aceita apertar um pouco antes ou depois)
            jumpBuf = coyote = 0;
            velY = 5.6f; if (slideT > 0) { slideT = 0; slideCd = .12f; stamina = 1; } grounded = false;
        }
        float nx = p.x + velX * dt, nz = p.z + velZ * dt;
        if (isBR()) {   // mundo do battle royale: sobe degraus, telhados e morros
            const float hgt = p.crouch ? 1.25f : 1.75f, step = grounded ? .55f : .15f;
            if (!brBlocked(nx, p.z, p.y, hgt, .32f, step)) p.x = nx; else velX = 0;
            if (!brBlocked(p.x, nz, p.y, hgt, .32f, step)) p.z = nz; else velZ = 0;
            velY -= (velY < 0 ? 19.f : 15.f) * dt; p.y += velY * dt;
            if (velY > 0 && brBlocked(p.x, p.z, p.y, 1.8f, .3f)) velY = 0;   // bateu a cabeca
            const float g = brFloor(p.x, p.z, p.y, .3f);
            if (p.y < g || (grounded && velY <= 0 && p.y - g < .6f)) {
                if (velY < -15) { const float dmg = (-velY - 15) * 4; puff(p.x, g + .05f, p.z, 12, 2.2f, .6f, .55f, .47f, .06f, .4f, 2); if (!isClient && !m.p[me].bot) m.p[me].hp = std::max(1.f, m.p[me].hp - dmg); }
                if (velY < -4) { landDip = std::min(1.f, -velY / 8); velX *= .7f; velZ *= .7f; SetSoundVolume(sndStep, 1); sfx(sndStep); }
                p.y = g; velY = 0;
            }
        } else {
        if (groundH(nx, p.z, 0.3f) <= p.y + 0.05f) p.x = nx; else velX = 0;
        // parede invisivel durante os 5s: cada time fica na sua base
        bool blocked = m.buy && m.freeze > 0 && (p.team == 0 ? nz > 5 * CELL && nz > p.z : nz < (MS - 5) * CELL && nz < p.z);
        if (!blocked && groundH(p.x, nz, 0.3f) <= p.y + 0.05f) p.z = nz; else velZ = 0;
        velY -= (velY < 0 ? 19.f : 15.f) * (m.mode == M_TRAIN && optLowGrav ? .4f : 1.f) * dt; p.y += velY * dt;   // cai mais rapido do que sobe
        float g = groundH(p.x, p.z, 0.3f);
        if (p.y < g) {
            if (velY < -4) {   // impacto da aterrissagem
                landDip = std::min(1.f, -velY / 8); velX *= .7f; velZ *= .7f;
                puff(p.x, g + .05f, p.z, 10, 2.2f, .6f, .55f, .47f, .06f, .4f, 2);
                SetSoundVolume(sndStep, 1); sfx(sndStep);
            }
            p.y = g; velY = 0;
        }
        }
    }
    hspeed = std::hypot(velX, velZ);
    if (slideT > 0 && grounded && frand() < dt * 30) puff(p.x, p.y + .05f, p.z, 2, 1.6f, .62f, .57f, .48f, .07f, .45f, -.5f);
    moveAmt = grounded && slideT <= 0 ? std::min(1.f, hspeed / 7.5f) : 0;
    if (hspeed > .6f && grounded && slideT <= 0) {
        float before = bob; bob += dt * (3.5f + hspeed * 1.15f);
        if ((int)(before / 3.14159f) != (int)(bob / 3.14159f) && !p.crouch) { SetSoundVolume(sndStep, tac ? 1.f : sprinting ? .85f : .45f); SetSoundPitch(sndStep, .92f + frand() * .16f); sfx(sndStep); }
    }
    // camera: altura, inclinacao, campo de visao e balanco da arma suavizados
    const float blend = std::min(1.f, dt * 11);
    eyeH += ((slideT > 0 ? .70f : p.crouch ? 1.05f : 1.65f) - eyeH) * blend;
    landDip = std::max(0.f, landDip - dt * 3.5f);
    fovKick += ((slideT > 0 ? 15.f : tac ? 11.f : sprinting ? 6.f : 0.f) - fovKick) * blend * .7f;
    float side = -velX * cy + velZ * sy;   // velocidade lateral
    camRoll += ((slideT > 0 ? -7.5f : -side * .28f + (sprinting ? std::sin(bob) * (tac ? 1.5f : .7f) : 0.f)) - camRoll) * blend;
    sprintPose += ((sprinting && !tac ? 1.f : 0.f) - sprintPose) * std::min(1.f, dt * 11);
    tacPose += ((tac ? 1.f : 0.f) - tacPose) * std::min(1.f, dt * 10);
    swayX += (std::max(-.03f, std::min(.03f, -mouseDX * .0007f)) - swayX) * blend;
    swayY += (std::max(-.025f, std::min(.025f, mouseDY * .0006f + velY * .004f)) - swayY) * blend;

    float aim = aimKey && !sprinting && sprintOut < .12f && reloadT <= 0 && healT <= 0 && plateT <= 0 && knifeT <= 0 ? 1.f : 0.f;
    ads += (aim - ads) * std::min(1.f, dt * ADS_RATE[gc] * md.ads * (slideT > 0 ? .85f : 1.f));
    if (m.freeze > 0 || p.use || healT > 0 || plateT > 0) return;   // sem atirar antes do round comecar
    float reload = w.reload * md.reload;
    reloadDur = isShotgun(cw) ? reload * .22f : reload;
    if (isShotgun(cw) && reloadT > 0 && ammo > 0 && pressed[K_LMB]) reloadT = 0;   // interrompe a recarga cartucho a cartucho
    // luneta balanca; SHIFT prende a respiracao
    const bool glassSight = (builtinScope(cw) && at[SL_SIGHT] == 0) || at[SL_SIGHT] == 3 || at[SL_SIGHT] == 4 || at[SL_SIGHT] == 11;
    const bool hold = keys[K_SHIFT] && breath > 0 && ads > .8f && glassSight;
    breath = std::max(0.f, std::min(3.f, breath + (hold ? -dt : dt * .6f)));
    const float wob = glassSight && ads > .8f ? (hold ? .0008f : p.crouch ? .004f : .008f) : 0.f;
    swayAimX = std::sin((float)GetTime() * 1.3f) * wob; swayAimY = std::sin((float)GetTime() * 2.1f) * wob * .7f;
    // granadas: segure para ver a trajetoria, solte para jogar
    const int gkeys[3] = {'G', 'Q', 'F'};
    for (int k = 0; k < 3; k++) if (pressed[gkeys[k]] && grenades[k] > 0 && aimKind < 0) aimKind = k;
    if (aimKind >= 0 && !keys[gkeys[aimKind]]) {
        const float pit = p.pitch + .18f, sp = 17.f;
        const float vx = std::sin(p.yaw) * std::cos(pit) * sp, vy = std::sin(pit) * sp, vz = std::cos(p.yaw) * std::cos(pit) * sp;
        if (isClient) { Packet k = {MAGIC, PK_NADE, me, 0, aimKind, sv.country, 0, p}; k.pl.sx = vx; k.pl.sy = vy; k.pl.sz = vz; sendTo(k, hostAddr); }
        else throwNade(me, aimKind, p.x, p.y + eyeH, p.z, vx, vy, vz);
        grenades[aimKind]--; aimKind = -1; cd = std::max(cd, .5f); reloadT = 0; sfx(sndKnife);
    }
    // faca
    knifeT -= dt; inspectT -= dt;
    if ((pressed['V'] || (p.hold && keys[K_LMB])) && knifeT <= 0 && healT <= 0 && plateT <= 0) {
        knifeT = .55f; reloadT = 0; cd = std::max(cd, .55f); sfx(sndKnife);
        int best = -1; float bd = 2.3f;
        for (int i = 0; i < MAXP; i++) {
            const Player& o = m.p[i]; if (i == me || !o.active || !o.alive || o.team == p.team) continue;
            const float dx = o.x - p.x, dz = o.z - p.z, d = std::hypot(dx, dz);
            if (d < bd && (dx * std::sin(p.yaw) + dz * std::cos(p.yaw)) > d * .6f && !wallBetween(p.x, p.y + 1.3f, p.z, o.x, o.y + 1.2f, o.z)) { best = i; bd = d; }
        }
        if (best >= 0) {
            const Player& o = m.p[best];
            const bool back = std::sin(p.yaw) * std::sin(o.yaw) + std::cos(p.yaw) * std::cos(o.yaw) > .5f;
            const float dmg = p.hold == 1 ? (back ? 70.f : 35.f) : back ? 250.f : p.hold >= 2 ? 90.f : 70.f;
            hitMark = .15f; sfx(sndHit); nums.push_back({o.x, o.y + 1.6f, o.z, .8f, (int)dmg, back});
            if (cfg.blood) puff(o.x, o.y + 1.2f, o.z, 14, 3, .65f, .02f, .02f, .05f, .5f, 9);
            if (isClient) { Packet k = {MAGIC, PK_HIT, me, best, WK_KNIFE, sv.country, dmg, p}; sendTo(k, hostAddr); }
            else damage(me, best, dmg, WK_KNIFE);
        }
    }
    if (pressed['I'] && reloadT <= 0) inspectT = 2.6f;
    if (pressed['B']) { semiAuto = !semiAuto; toast(semiAuto ? "MODO SEMI" : "MODO AUTOMATICO"); sfx(sndUi); }
    if (pressed['H']) hudHidden = !hudHidden;
    if (pressed['Z']) {   // marcar o lugar para onde olha
        const float dx = std::sin(p.yaw) * std::cos(p.pitch), dy = std::sin(p.pitch), dz = std::cos(p.yaw) * std::cos(p.pitch);
        if (bulletImpact(p.x, p.y + eyeH, p.z, dx, dy, dz, 60, pingPos)) { pingT = 8; sfx(sndDing); }
    }
    // municao no chao
    for (size_t i = 0; i < drops.size();) {
        drops[i].t -= dt;
        if (std::hypot(drops[i].x - p.x, drops[i].z - p.z) < 1.2f && reserve < magSize(cw) * 10) { reserve += magSize(cw); toast("+ MUNICAO"); sfx(sndReload); drops.erase(drops.begin() + i); }
        else if (drops[i].t <= 0) drops.erase(drops.begin() + i); else i++;
    }
    if (p.hp < 30 && (heartT -= dt) <= 0) { heartT = .8f; sfx(sndHeart); }
    if (p.hold) { reloadT = 0; aimKind = -1; return; }   // sem arma na mao: nao atira nem recarrega
    const bool wantReload = pressed['R'] || (cfg.autoReload && ammo <= 0);
    if (wantReload && ammo < magSize(cw) && reserve > 0 && reloadT <= 0 && knifeT <= 0) { reloadT = isShotgun(cw) ? reload * .22f : reload; inspectT = 0; sfx(sndReload); }
    if (reloadT > 0 && (reloadT -= dt) <= 0) {
        if (isShotgun(cw)) {   // escopetas: um cartucho por vez
            if (reserve > 0) { ammo++; reserve--; sfx(sndReload); }
            reloadT = ammo < magSize(cw) && reserve > 0 ? reload * .22f : 0;
        } else {
        const int full = magSize(cw) + (ammo > 0 ? 1 : 0), take = std::min(full - ammo, reserve);   // recarga tatica: +1 na camara
        ammo += take; reserve -= take; sfx(sndReload);
        }
    }
    fireBuf = pressed[K_LMB] ? .35f : fireBuf - dt;   // no semi, o clique durante a saida da corrida nao se perde
    if ((semiAuto ? fireBuf > 0 : keys[K_LMB]) && cd <= 0 && drawT <= 0 && reloadT <= 0 && !sprinting && sprintOut <= 0 && knifeT <= 0 && aimKind < 0) {
        if (ammo <= 0) { if (reserve > 0 && cfg.autoReload) { reloadT = isShotgun(cw) ? reload * .22f : reload; sfx(sndReload); } else { cd = .25f; sfx(sndDry); } return; }
        st.shots++; inspectT = 0; fireBuf = 0;
        { const float ry = std::cos(p.yaw), rz = -std::sin(p.yaw);   // capsula saindo da arma
          if (parts.size() < 700) parts.push_back({p.x + std::sin(p.yaw) * .5f - ry * .22f, p.y + eyeH - .22f, p.z + std::cos(p.yaw) * .5f - rz * .22f, -ry * 2.2f, 1.6f, -rz * 2.2f, .7f, .022f, 12, .85f, .65f, .2f}); }
        if (!(m.mode == M_TRAIN && optInfinite)) ammo--;
        cd = w.delay; flashT = 0.05f; flashSeed = frand(); kick = 1; fovPunch = std::min(1.f, fovPunch + .55f); rollPunch += (frand() - .5f) * (.5f + w.recoil * 18); shotBloom = std::min(1.45f, shotBloom + (w.delay < .09f ? .19f : .14f));
        {   // som do disparo conforme a classe
            static const float pitch[NW] = {1.f, 1.08f, .92f, .92f, .95f, 1.12f, 1.02f, .94f, .86f, 1.05f, .84f, 1.1f,
                1.03f, .80f, 1.14f, .88f, .82f, .78f, .90f, 1.20f, .62f, .80f,
                1.20f, .86f, .90f, .96f, 1.06f};
            const bool quiet = at[SL_MUZZLE] == 1 || at[SL_MUZZLE] == 4;
            Sound& snd = sndGun[quiet ? 6 : gc - 1][gunVoice = (gunVoice + 1) % NVOICE];
            SetSoundPitch(snd, pitch[std::clamp(cw, 0, NW - 1)] * (.96f + frand() * .08f)); sfx(snd);
        }
        const float acc = md.spread, range = (isBR() ? brRangeOf(cw) : w.range) * md.range;
        float moveSpread = 1.f + std::min(1.f, hspeed / 7.5f) * .58f;
        if (p.crouch) moveSpread *= .78f;
        if (!grounded) moveSpread *= 1.65f;
        if (slideT > 0) moveSpread *= 1.45f;
        float spread = acc * w.spread * (1 - ads * 0.80f) * moveSpread * (1.f + shotBloom);
        for (int n = 0; n < w.pellets; n++) {
            float yaw = p.yaw + swayAimX + (frand() - 0.5f) * spread * 2, pit = p.pitch + swayAimY + (frand() - 0.5f) * spread * 2;
            float dx = std::sin(yaw) * std::cos(pit), dy = std::sin(pit), dz = std::cos(yaw) * std::cos(pit);
            bool head = false;
            float mult = 1, dist = 0;
            int t = raycast(me, p.x, p.y + eyeH, p.z, dx, dy, dz, range, head, w.pellets == 1 && w.dmg >= 25, mult, dist);
            Vector3 hitAt;
            if (t < 0 && bulletImpact(p.x, p.y + eyeH, p.z, dx, dy, dz, range, hitAt)) {
                puff(hitAt.x, hitAt.y, hitAt.z, 5, 2.5f, 1, .75f, .3f, .03f, .25f, 8); marks.push_back({hitAt.x, hitAt.y, hitAt.z});
                if (marks.size() > 120) marks.erase(marks.begin());
            }
            if (n == 0 && (shotIdx % 2 == 0 || w.delay > .15f)) {   // tracante da propria arma
                const float d = t >= 0 ? dist : std::min(30.f, w.range), rx = -std::cos(p.yaw), rz = std::sin(p.yaw), side = .14f * (1 - ads);
                const float mx0 = p.x + dx * 1.1f + rx * side, my0 = p.y + eyeH + dy * 1.1f - .07f - .03f * (1 - ads), mz0 = p.z + dz * 1.1f + rz * side;
                if (d > 3) tracers.push_back({mx0, my0, mz0, p.x + dx * d, p.y + eyeH + dy * d, p.z + dz * d, .045f});
            }
            if (n == 0) {   // ponto final do tiro, para os outros verem o rastro
                float d = t >= 0 ? std::hypot(m.p[t].x - p.x, m.p[t].z - p.z) : 25.f;
                fireShot(me, p.x + dx * d, p.y + 1.5f + dy * d, p.z + dz * d);
            }
            if (t >= 0 && m.p[t].team != p.team) {
                const float perto = range * (w.pellets > 1 ? .25f : .45f);   // queda de dano com a distancia
                const float fall = 1.f - (1.f - (w.pellets > 1 ? .35f : .75f)) * std::max(0.f, std::min(1.f, (dist - perto) / (range - perto)));
                float dmg = w.dmg * (head ? 1.8f : 1.f) * mult * (gc == 4 ? 1.f : fall);
                hitMark = 0.18f; st.hits++; lastHead = head ? .2f : 0; hitKind = m.p[t].armor > 0 ? 1 : 0;
                SetSoundPitch(sndHit, head ? 1.45f : 1.f); sfx(sndHit); if (hitKind == 1) sfx(sndArmorHit);
                nums.push_back({p.x + dx * dist, p.y + eyeH + dy * dist + .25f, p.z + dz * dist, .8f, (int)(dmg + .5f), head});
                if (cfg.blood) puff(p.x + dx * dist, p.y + eyeH + dy * dist, p.z + dz * dist, 6, 2.5f, .65f, .02f, .02f, .045f, .4f, 9);
                if (head && m.breakTimer <= 0) { headT = 1.4f; sfx(sndHead); }
                if (isClient) { Packet k = {MAGIC, PK_HIT, me, t, cw | (head ? WF_HEAD : 0), sv.country, dmg, p}; sendTo(k, hostAddr); }
                else damage(me, t, dmg, cw | (head ? WF_HEAD : 0));
            }
        }
        const float rec = md.recoil * (at[SL_GRIP] == 3 && p.crouch ? .6f : 1.f);   // bipe: firme agachado
        // padrao de recuo: 1o tiro "chuta", depois sobe e balanca de lado sempre do mesmo jeito (da para aprender)
        const float climb = shotIdx == 0 ? 1.35f : shotIdx < 8 ? 1.f : .82f;
        const float drift = std::sin(shotIdx * .47f + cw * 1.7f) * .55f + (cw % 2 ? .22f : -.22f);
        const float power = w.recoil * rec * (1 - ads * .2f) * (p.crouch && slideT <= 0 ? .85f : 1.f);
        recPendP += power * climb;
        recPendY += power * (drift * .55f + (frand() - .5f) * .18f);
        shotIdx++; sinceShot = 0;
    }
}

// ===================== RENDERIZACAO 3D =====================
static float fogEnd = 0, camX = 0, camZ = 0, dayR = 1, dayG = 1, dayB = 1;   // neblina e luz do horario
static void vert(float x, float y, float z, float r, float g, float b) {
    float f = fogEnd > 0 ? std::max(0.f, std::min(1.f, (std::hypot(x - camX, z - camZ) - 20) / (fogEnd - 20))) : 0;
    rlColor4f((r + (.55f - r) * f) * dayR, (g + (.7f - g) * f) * dayG, (b + (.85f - b) * f) * dayB, 1);
    rlVertex3f(x, y, z);
}
static void box(float x, float y, float z, float w, float h, float d, float r, float g, float b) {
    float X = x + w, Y = y + h, Z = z + d;
    auto face = [](float k, float cr, float cg, float cb, Vector3 a, Vector3 b2, Vector3 c, Vector3 e) {
        for (Vector3 v : {a, b2, c, e}) vert(v.x, v.y, v.z, cr * k, cg * k, cb * k);
    };
    rlBegin(RL_QUADS);
    face(1.0f, r, g, b, {x,Y,z}, {X,Y,z}, {X,Y,Z}, {x,Y,Z});
    face(0.8f, r, g, b, {x,y,z}, {X,y,z}, {X,Y,z}, {x,Y,z});
    face(0.8f, r, g, b, {x,y,Z}, {X,y,Z}, {X,Y,Z}, {x,Y,Z});
    face(0.6f, r, g, b, {x,y,z}, {x,y,Z}, {x,Y,Z}, {x,Y,z});
    face(0.6f, r, g, b, {X,y,z}, {X,y,Z}, {X,Y,Z}, {X,Y,z});
    rlEnd();
}
// squeeze: comprime a profundidade para a arma ficar na frente do cenario.
// A matriz e montada aqui porque os dois caminhos OpenGL da raylib multiplicam em ordens diferentes.
static void perspective(float fov, float aspect, float n, float f, bool squeeze = false) {
    float t = n * std::tan(fov * 3.14159f / 360);
    float za = -(f + n) / (f - n), zb = -2 * f * n / (f - n);
    if (squeeze) { za = 0.1f * za + 0.9f; zb *= 0.1f; }
    float mat[16] = {n / (t * aspect), 0, 0, 0,   0, n / t, 0, 0,   0, 0, za, -1,   0, 0, zb, 0};
    rlDrawRenderBatchActive();
    rlMatrixMode(RL_PROJECTION); rlLoadIdentity(); rlMultMatrixf(mat);
    rlMatrixMode(RL_MODELVIEW); rlLoadIdentity();
}
// ===================== MODELOS DAS ARMAS =====================
// Perfis laterais (z, y) extrudados com chanfro + canos cilindricos. A arma aponta para -z.
struct Col { float r, g, b; bool pat = false; };   // pat: recebe a textura da camuflagem animada
struct P2 { float z, y; };
static const Col METAL = {.30f,.31f,.34f}, DARK = {.18f,.18f,.20f}, STEEL = {.55f,.56f,.60f}, POLY = {.25f,.25f,.27f};
static bool gunHi = false;   // modelo detalhado: primeira pessoa e oficina
static long gunTris = 0;
static constexpr long GUN_DETAIL_TARGET = 100000; // alvo de triangulos para modelos em qualidade alta
static bool goldParts = false;
static int themeParts = 0;   // 1 = vermelho e preto (rubi), 2 = indigo estelar (nebula)
static float camoU = 0, camoV = 0;
static bool skipSight = false;   // mira animada e desenhada fora do cache
static unsigned int camoTex = 0;
// ASCENSAO 100: textura redesenhada a cada quadro - plasma que escorre, veios de ouro, raios e estrelas
static unsigned int flowTexture(bool ruby) {
    const int N = 192;
    static Texture2D texs[2] = {};
    static std::vector<Color> px(N * N);
    static float sn[1024];
    static double lasts[2] = {-1, -1};
    Texture2D& tex = texs[ruby]; double& last = lasts[ruby];
    if (!tex.id) {
        for (int i = 0; i < 1024; i++) sn[i] = std::sin(i * 6.2831853f / 1024);
        Image img = GenImageColor(N, N, Color{20, 4, 40, 255});
        tex = LoadTextureFromImage(img); UnloadImage(img);
        SetTextureWrap(tex, TEXTURE_WRAP_REPEAT);
        SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
    }
    const double now = GetTime();
    if (last >= 0 && now - last < 1.0 / 30) return tex.id;
    last = now;
    const float t = (float)now;
    auto S = [&](float a) { return sn[(int)(a * 162.97466f) & 1023]; };   // seno rapido em radianos
    auto mix = [](float a, float b, float k) { return a + (b - a) * k; };
    // cores que se revezam: violeta -> magenta -> ciano -> azul
    static const float gemas[4][3] = {{95,20,220},{235,25,150},{0,215,235},{40,75,255}};
    static const float rubis[4][3] = {{215,0,12},{8,0,0},{255,25,20},{40,0,4}};           // vermelho e preto
    const float (*pal)[3] = ruby ? rubis : gemas;
    const float phase = std::fmod(t * .28f, 4.f);
    const int c0 = (int)phase & 3, c1 = (c0 + 1) & 3, c2 = (c0 + 2) & 3;
    const float ck = phase - (int)phase;
    float A[3], B[3];
    for (int k = 0; k < 3; k++) { A[k] = mix(pal[c0][k], pal[c1][k], ck); B[k] = mix(pal[c1][k], pal[c2][k], ck); }
    if (ruby) { A[0] = 6; A[1] = 0; A[2] = 0; B[0] = 205 + 50 * std::sin(t * 1.4f); B[1] = 6; B[2] = 14; }   // sempre preto contra vermelho
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        const float u = x * 6.2831853f / N + 62.831853f, v = y * 6.2831853f / N + 62.831853f;
        const float wu = u + .95f * S(v + t * .9f) + .45f * S(2 * v - u + 62.8f - t * 1.3f);
        const float wv = v + .95f * S(u - t * .7f + 628.3f) + .45f * S(2 * u + v + t * 1.1f);
        const float f = S(2 * wu + wv) + .8f * S(2 * wv - wu + t * .8f);          // -1.8 .. 1.8
        const float k = std::max(0.f, std::min(1.f, f * .45f + .5f));
        float depth = .18f + .82f * std::max(0.f, std::min(1.f, .55f + .55f * S(wu - wv + t * .6f + 628.3f)));
        float r = mix(A[0], B[0], k) * depth, g = mix(A[1], B[1], k) * depth, b = mix(A[2], B[2], k) * depth;
        const float gold = std::max(0.f, 1.f - std::fabs(S(f * 2.4f - t * 1.8f + 628.3f)) * 5.5f);   // veios de ouro liquido
        if (gold > 0) {
            if (ruby) { r = mix(r, 255, gold); g = mix(g, 25 + 120 * gold * gold * gold, gold); b = mix(b, 10 + 60 * gold * gold * gold, gold); }   // lava
            else { r = mix(r, 255, gold); g = mix(g, 196 + 55 * gold * gold, gold); b = mix(b, 45 + 180 * gold * gold * gold, gold); }
        }
        const float ray = std::max(0.f, 1.f - std::fabs(S(3 * wu - 2 * wv + t * 2.6f)) * 14.f);       // raios
        const float gate = std::max(0.f, S(u + 2 * v - t * 3.1f + 628.3f));
        r += (ruby ? 255 : 170) * ray * gate; g += (ruby ? 70 : 240) * ray * gate; b += (ruby ? 55 : 255) * ray * gate;
        float sweep = std::max(0.f, S(u + v - t * 2.4f + 628.3f));                                     // reflexo que atravessa
        sweep *= sweep; sweep *= sweep; sweep *= sweep; sweep *= sweep;
        r += 120 * sweep; g += (ruby ? 15 : 110) * sweep; b += (ruby ? 15 : 130) * sweep;
        const unsigned h = (unsigned)(x / 3) * 73856093u ^ (unsigned)(y / 3) * 19349663u;              // estrelas piscando
        if (h % 53u == 0) {
            float tw = std::max(0.f, S(t * 3.5f + (h % 628u) * .01f)); tw *= tw * tw;
            if (x % 3 == 1 || y % 3 == 1) { r += 255 * tw; g += (ruby ? 60 : 255) * tw; b += (ruby ? 50 : 255) * tw; }
        }
        px[y * N + x] = {(unsigned char)std::min(255.f, r), (unsigned char)std::min(255.f, g), (unsigned char)std::min(255.f, b), 255};
    }
    rlDrawRenderBatchActive();
    UpdateTexture(tex, px.data());
    return tex.id;
}
// ruido que se repete sem emenda, usado nas nuvens da nebulosa
static void buildNoise(std::vector<float>& out, int N, unsigned seed) {
    out.assign(N * N, 0.f);
    float total = 0, amp = 1;
    for (int cells = 3; cells <= 24; cells *= 2, amp *= .55f) {
        auto h = [&](int x, int y) { unsigned n = (unsigned)(x % cells) * 374761393u + (unsigned)(y % cells) * 668265263u + seed + (unsigned)cells * 2246822519u;
            n = (n ^ (n >> 13)) * 1274126177u; return (float)((n ^ (n >> 16)) & 1023) / 1023.f; };
        for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
            float fx = (float)x * cells / N, fy = (float)y * cells / N; int ix = (int)fx, iy = (int)fy;
            float ax = fx - ix, ay = fy - iy; ax = ax * ax * (3 - 2 * ax); ay = ay * ay * (3 - 2 * ay);
            float a = h(ix, iy) + (h(ix + 1, iy) - h(ix, iy)) * ax, b = h(ix, iy + 1) + (h(ix + 1, iy + 1) - h(ix, iy + 1)) * ax;
            out[y * N + x] += amp * (a + (b - a) * ay);
        }
        total += amp;
    }
    float lo = 1, hi = 0;
    for (float& v : out) { v /= total; lo = std::min(lo, v); hi = std::max(hi, v); }
    for (float& v : out) v = (v - lo) / std::max(.001f, hi - lo);
}
static unsigned int nebulaTexture() {
    const int N = 192;
    static Texture2D tex = {};
    static std::vector<Color> px(N * N);
    static std::vector<float> n1, n2, n3;
    static double last = -1;
    if (!tex.id) {
        buildNoise(n1, N, 11u); buildNoise(n2, N, 977u); buildNoise(n3, N, 5231u);
        Image img = GenImageColor(N, N, Color{8, 4, 24, 255});
        tex = LoadTextureFromImage(img); UnloadImage(img);
        SetTextureWrap(tex, TEXTURE_WRAP_REPEAT);
        SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
    }
    const double now = GetTime();
    if (last >= 0 && now - last < 1.0 / 30) return tex.id;
    last = now;
    const float t = (float)now;
    auto at = [&](const std::vector<float>& n, int x, int y) { return n[((y % N + N) % N) * N + (x % N + N) % N]; };
    const int d1 = (int)(t * 9), d2 = (int)(t * 6), d3 = (int)(t * 14);
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        const int wx = (int)((at(n3, x + d2, y) - .5f) * 46), wy = (int)((at(n3, x, y - d2) - .5f) * 46);   // nuvens se contorcem
        const float a = at(n1, x + d1 + wx, y + wy), b = at(n2, x - d2 + wy, y + d1 / 2 + wx), dust = at(n3, x + wx - d3 / 2, y + wy);
        float roxo = std::max(0.f, a - .38f) * 1.9f, azul = std::max(0.f, b - .45f) * 2.1f;
        roxo *= roxo; azul *= azul;
        float core = std::max(0.f, a + b - 1.28f) * 2.4f;                       // nucleos brilhantes
        float r = 7 + 215 * roxo + 10 * azul + 255 * core;
        float g = 3 + 35 * roxo + 165 * azul + 150 * core;
        float bl = 26 + 250 * roxo + 250 * azul + 215 * core;
        const float shade = 1.f - std::max(0.f, dust - .62f) * 1.5f;            // faixas de poeira escura
        r *= shade; g *= shade; bl *= shade;
        px[y * N + x] = {(unsigned char)std::min(255.f, r), (unsigned char)std::min(255.f, g), (unsigned char)std::min(255.f, bl), 255};
    }
    auto light = [&](int x, int y, float cr, float cg, float cb, float k) {
        Color& c = px[((y % N + N) % N) * N + (x % N + N) % N];
        c.r = (unsigned char)std::min(255.f, c.r + cr * k); c.g = (unsigned char)std::min(255.f, c.g + cg * k); c.b = (unsigned char)std::min(255.f, c.b + cb * k);
    };
    for (unsigned i = 0; i < 170; i++) {   // estrelas piscando; as maiores com brilho em cruz
        const unsigned h = i * 2654435761u;
        const int x = (int)((h >> 3) % N) + d2 / 3, y = (int)((h >> 13) % N);
        const float tw = .55f + .45f * std::sin(t * (1.5f + (h % 7) * .5f) + (float)(h % 628) * .01f);
        const bool big = i % 14 == 0;
        light(x, y, 255, 250, 255, tw);
        if (big) for (int d = 1; d <= 5; d++) { const float k = tw * (1.f - d / 6.f);
            light(x + d, y, 210, 220, 255, k); light(x - d, y, 210, 220, 255, k); light(x, y + d, 210, 220, 255, k); light(x, y - d, 210, 220, 255, k); }
    }
    for (int s = 0; s < 2; s++) {   // estrelas cadentes
        const float cyc = t * .45f + s * .53f, life = cyc - std::floor(cyc);
        const int id = (int)cyc * 71 + s * 97;
        const float hx = (float)(id % N) + life * 150, hy = (float)((id * 3) % N) + life * 70;
        for (int d = 0; d < 26; d++) light((int)(hx - d * 1.0f), (int)(hy - d * .47f), 190, 225, 255, (1.f - d / 26.f) * std::sin(life * 3.14159f));
    }
    rlDrawRenderBatchActive();
    UpdateTexture(tex, px.data());
    return tex.id;
}
static unsigned int camoTexture(int camo) {
    if (camo == 11) return flowTexture(false);
    if (camo == 7) return flowTexture(true);
    if (camo == 8) return nebulaTexture();
    static unsigned int id = 0;
    const int N = 256;
    if (id) return id;
    Image img = GenImageColor(N, N, Color{5, 7, 15, 255});
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        const float u = x * 6.28318f / N, v = y * 6.28318f / N;
        // Veios prismáticos em camadas: base grafite, violeta profundo e energia ciano.
        const float field = std::sin(3.f*u + 1.7f*std::sin(2.f*v-u))
                          + .72f*std::sin(4.f*v - 1.4f*u)
                          + .38f*std::sin(5.f*(u+v));
        const float vein = std::max(0.f, 1.f - std::fabs(field - .22f)*7.f);
        const float glow = std::max(0.f, std::min(1.f, (field + .45f)*.62f));
        const float pulse = .5f + .5f*std::sin(u*2.f-v*3.f);
        const unsigned char r = (unsigned char)(7.f + 58.f*vein + 38.f*glow);
        const unsigned char g = (unsigned char)(9.f + 190.f*vein + 20.f*glow);
        const unsigned char b = (unsigned char)(19.f + 225.f*vein + 95.f*glow + 12.f*pulse);
        ImageDrawPixel(&img, x, y, Color{r,g,b,255});
    }
    Texture2D t = LoadTextureFromImage(img); UnloadImage(img);
    SetTextureWrap(t, TEXTURE_WRAP_REPEAT);
    SetTextureFilter(t, TEXTURE_FILTER_BILINEAR);
    return id = t.id;
}
static bool bakingGeo = false;
// valor do pulso de brilho: atual e maximo
static void camoPulse(int camo, float& now, float& top) {
    const float t = (float)GetTime(); now = top = 1;
    if (camo == CAMO_VOID) now = .94f + .06f * std::sin(t * 2.2f);
    else if (camo == CAMO_RUBY) { now = 1.15f + .12f * std::sin(t * 3.2f); top = 1.27f; }
    else if (camo == CAMO_MYTHIC) { now = 1.20f + .08f * std::sin(t * 1.6f); top = 1.28f; }
    else if (camo == CAMO_VENENO) now = .78f + .22f * std::sin(t * 3.2f);
    else if (camo == CAMO_ECLIPSE) now = .78f + .22f * std::sin(t * 2.4f + 1.f);
    else if (camo == CAMO_ASCENSAO) { now = 1.18f + .10f * std::sin(t * 3.f); top = 1.28f; }
}
static Col camoColor(int camo) {
    const Camo& cm = CAMOS[camo];
    float now, top; camoPulse(camo, now, top);
    const float p = bakingGeo ? top : now;
    if (camo == CAMO_VOID) return {.72f*p, .82f*p, 1.f*p, true};
    if (camo == CAMO_RUBY || camo == CAMO_MYTHIC || camo == CAMO_ASCENSAO) return {p, p, p, true};
    if (camo == CAMO_VENENO) return {.012f*p, .18f+.55f*p, .035f*p};   // verde eletrico sobre preto
    if (camo == CAMO_ECLIPSE) return {.20f*p, .045f*p, .62f*p};
    return {cm.r, cm.g, cm.b};
}
static void vtx(float x, float y, float z, const Col& c) {
    if (c.pat) rlTexCoord2f((z + x * .7f) * 4.f + camoU, -(y + x * .5f) * 4.f + camoV);
    rlVertex3f(x, y, z);
}
static void texOn(const Col& c) { if (c.pat) rlSetTexture(camoTex); }
static void texOff(const Col& c) { if (c.pat) rlSetTexture(rlGetTextureIdDefault()); }
static bool fpGun = false;    // arma na mao: a coronha fica no ombro, fora da tela
static void lit(float nx, float ny, float nz, Col c) {
    const bool gold = goldParts && !c.pat;
    if (gold) { float v = .55f + (c.r + c.g + c.b) * .55f; c = {std::min(1.f, .93f * v), std::min(1.f, .69f * v), .16f * v}; }
    if (themeParts && !c.pat) {
        const float v = c.r + c.g + c.b;
        if (themeParts == 1) c = v > .9f ? Col{.55f + v * .15f, .03f, .05f} : Col{.05f + v * .16f, .012f, .016f};
        else c = v > .9f ? Col{.35f + v * .2f, .30f + v * .18f, .75f + v * .1f} : Col{.04f + v * .12f, .03f + v * .08f, .10f + v * .35f};
    }
    float len = std::sqrt(nx*nx + ny*ny + nz*nz); if (len <= 0) len = 1;
    nx /= len; ny /= len; nz /= len;
    float key = std::max(0.f, nx * .48f + ny * .80f - nz * .36f);      // luz principal
    float fill = std::max(0.f, -nx * .85f + ny * .15f + nz * .50f);    // preenchimento
    float k = .46f + .60f * key + .24f * fill;
    // metais (tons frios) brilham; madeira e polimero quase nada
    float gloss = gold ? .42f : c.b >= c.r ? .15f + c.b * .55f : .07f;
    float h1 = std::max(0.f, -nx * .80f + ny * .56f + nz * .20f), h2 = std::max(0.f, nx * .80f + ny * .56f - nz * .20f);
    float spec = gloss * (std::pow(h1, 14.f) + std::pow(h2, 14.f));
    rlColor4f(std::min(1.f, c.r * k + spec), std::min(1.f, c.g * k + spec), std::min(1.f, c.b * k + spec * 1.08f), 1);
}
static void shape(const std::vector<P2>& pts, float hw, Col c, float bevel = .006f) {   // poligono convexo com borda arredondada
    int n = (int)pts.size(); float cz = 0, cy = 0;
    for (auto& p : pts) { cz += p.z / n; cy += p.y / n; }
    auto in = [&](P2 p, float t) { float dz = p.z - cz, dy = p.y - cy, d = std::hypot(dz, dy); float k = d > t * 2 ? (d - t) / d : 1 - .3f * t / bevel; return P2{cz + dz * k, cy + dy * k}; };
    float depth = std::min(bevel, hw * .5f), core = hw - depth;
    const int K = gunHi ? 24 : 1;
    texOn(c);
    rlBegin(RL_QUADS);
    for (int i = 0; i < n; i++) {
        P2 a = pts[i], b = pts[(i + 1) % n];
        float ez = b.z - a.z, ey = b.y - a.y, oz = ey, oy = -ez;
        if (oz * ((a.z + b.z) / 2 - cz) + oy * ((a.y + b.y) / 2 - cy) < 0) { oz = -oz; oy = -oy; }
        float l = std::hypot(oz, oy); if (l <= 0) l = 1;
        oz /= l; oy /= l;
        lit(0, oy, oz, c);
        vtx(-core, a.y, a.z, c); vtx(core, a.y, a.z, c); vtx(core, b.y, b.z, c); vtx(-core, b.y, b.z, c);
        gunTris += 2;
        for (float side : {-1.f, 1.f}) {
            P2 pa = a, pb = b; float px = core;
            for (int k = 1; k <= K; k++) {
                float th = 1.5708f * k / K, t = bevel * (1 - std::cos(th)), x = core + depth * std::sin(th);
                P2 qa = in(a, t), qb = in(b, t);
                Col e = c;
                if (gunHi) { float w = std::sin(3.14159f * (k - .5f) / K); w *= w * w; e.r += w * .075f; e.g += w * .075f; e.b += w * .08f; }   // quina gasta
                lit(side * std::sin(th - .7854f / K), oy * std::cos(th - .7854f / K), oz * std::cos(th - .7854f / K), e);
                vtx(side * px, pa.y, pa.z, c); vtx(side * px, pb.y, pb.z, c); vtx(side * x, qb.y, qb.z, c); vtx(side * x, qa.y, qa.z, c);
                pa = qa; pb = qb; px = x; gunTris += 2;
            }
            lit(side, .12f, 0, c);
            vtx(side * hw, cy, cz, c); vtx(side * hw, cy, cz, c); vtx(side * hw, pa.y, pa.z, c); vtx(side * hw, pb.y, pb.z, c);
            gunTris += 1;
        }
    }
    rlEnd();
    texOff(c);
}
static void tube(float z0, float z1, float y, float r, Col c, int seg = 14) {
    if (gunHi && seg >= 10) seg = 96;
    gunTris += seg * 4;
    texOn(c);
    rlBegin(RL_QUADS);
    for (int i = 0; i < seg; i++) {
        float a = i * 6.28318f / seg, b = (i + 1) * 6.28318f / seg, ax = std::cos(a) * r, ay = std::sin(a) * r, bx = std::cos(b) * r, by = std::sin(b) * r;
        lit(std::cos((a + b) / 2), std::sin((a + b) / 2), 0, c);
        vtx(ax, y + ay, z0, c); vtx(bx, y + by, z0, c); vtx(bx, y + by, z1, c); vtx(ax, y + ay, z1, c);
        for (float z : {z0, z1}) {
            lit(0, .2f, z == z0 ? 1.f : -1.f, c);
            vtx(0, y, z, c); vtx(0, y, z, c); vtx(ax, y + ay, z, c); vtx(bx, y + by, z, c);
        }
    }
    rlEnd();
    texOff(c);
}
static void ring(float z0, float z1, float y, float rOut, float rIn, Col c) {   // tubo oco
    const int seg = gunHi ? 96 : 16;
    texOn(c);
    rlBegin(RL_QUADS);
    for (int i = 0; i < seg; i++) {
        float a = i * 6.28318f / seg, b = (i + 1) * 6.28318f / seg, ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b);
        for (float r : {rOut, rIn}) {
            float n = r == rOut ? 1.f : -1.f;
            lit(n * std::cos((a + b) / 2), n * std::sin((a + b) / 2), 0, c);
            vtx(ca * r, y + sa * r, z0, c); vtx(cb * r, y + sb * r, z0, c); vtx(cb * r, y + sb * r, z1, c); vtx(ca * r, y + sa * r, z1, c);
        }
        for (float z : {z0, z1}) {
            lit(0, .2f, z == z0 ? 1.f : -1.f, c);
            vtx(ca * rIn, y + sa * rIn, z, c); vtx(cb * rIn, y + sb * rIn, z, c); vtx(cb * rOut, y + sb * rOut, z, c); vtx(ca * rOut, y + sa * rOut, z, c);
        }
    }
    gunTris += seg * 8;
    rlEnd();
    texOff(c);
}
static void glass(float z, float y, float hx, float hy, bool round) {   // lente transparente
    rlDrawRenderBatchActive(); rlDisableDepthMask();
    rlBegin(RL_QUADS);
    rlColor4f(.55f, .85f, 1, .10f);
    if (round) for (int i = 0; i < 64; i++) {
        float a = i * .09817477f, b = (i + 1) * .09817477f;
        rlVertex3f(0, y, z); rlVertex3f(0, y, z); rlVertex3f(std::cos(a) * hx, y + std::sin(a) * hy, z); rlVertex3f(std::cos(b) * hx, y + std::sin(b) * hy, z);
    } else { rlVertex3f(-hx, y - hy, z); rlVertex3f(hx, y - hy, z); rlVertex3f(hx, y + hy, z); rlVertex3f(-hx, y + hy, z); }
    rlEnd();
    rlDrawRenderBatchActive(); rlEnableDepthMask();
}
static float topY(int id) { return id == 25 || id == 26 ? .104f : id == 14 ? .090f : id == 20 ? .062f : id >= 12 ? .072f : id == PISTOL ? .045f : id == 6 ? .068f : id == 7 ? .044f : id >= 8 ? .083f : .049f; }   // topo da arma
static const float LENTE_ALT[7] = {.030f, .040f, .042f, .042f, .048f, .044f, .034f};
static float sightHeight(int id, int sight) { float base = topY(id);
    if (id == 1 && sight == 0) return .079f;
    if (sight >= 6) return base + LENTE_ALT[sight - 6];
    if (sight == 0 && builtinScope(id)) return base + .042f;
    if (sight == 0 && id >= 22) return id >= 25 ? .122f : .098f;
    if (sight == 0 && id >= 12) return id == 20 ? .076f : .098f;
    if (sight == 0 && id >= 6) return id == 6 ? .079f : id == 7 ? .056f : .098f; return sight == 1 || sight == 5 ? base + .034f : sight == 2 ? base + .040f : sight == 3 || sight == 4 ? base + .042f : base + .022f; }
struct Frame { float back, front, barrel, barrelR, magZ, handZ; };
static const Frame FR[NW] = {
    { .02f, -.25f, .22f, .011f, -.13f, -.31f},   // falcao ar
    { .02f, -.20f, .10f, .011f, -.12f, -.23f},   // vespa smg
    { .02f, -.19f, .36f, .015f, -.10f, -.34f},   // trovao 12
    { .02f, -.24f, .44f, .012f, -.12f, -.30f},   // mirante sniper
    { .03f, -.28f, .26f, .015f, -.15f, -.35f},   // touro lmg
    { .02f, -.15f, .02f, .009f,  .00f, -.09f},   // grilo pistol
    { .096f, -.077f, .056f, .010f, -.070f, -.165f},   // mp5
    { .075f, -.157f, .154f, .009f, -.190f, -.265f},   // mp40
    { .091f, -.173f, .012f, .010f, -.120f, -.228f},   // ump
    { .112f, -.128f, .155f, .010f, -.060f, -.190f},   // m4a1
    { .106f, -.145f, .175f, .011f, -.060f, -.270f},   // kastov 762
    { .092f, -.200f, .085f, .010f,  .148f, -.135f},   // ram-7
    { .092f, -.205f, .090f, .010f,  .147f, -.135f},   // lince bp
    { .092f, -.253f, .120f, .010f, -.050f, -.175f},   // aguia dmr
    { .092f, -.154f, .055f, .010f, -.045f, -.110f},   // enxame p50
    { .092f, -.258f, .085f, .012f, -.060f, -.180f},   // colosso mg
    { .092f, -.237f, .120f, .013f, -.110f, -.150f},   // ciclone 12
    { .092f, -.220f, .150f, .010f, -.045f, -.170f},   // gaviao sr
    { .092f, -.224f, .095f, .010f, -.050f, -.165f},   // bisao br
    { .092f, -.095f, .045f, .009f,  .060f, -.075f},   // picada 9
    { .060f, -.188f, .002f, .010f, -.015f,  .015f},   // marreta .50
    { .092f, -.237f, .190f, .012f, -.050f, -.190f},   // tita .50
    { .115f, -.125f, .045f, .010f, -.074f, -.105f},   // vetor 45
    { .115f, -.141f, .170f, .010f, -.060f, -.105f},   // ak-47
    { .115f, -.189f, .125f, .011f, -.060f, -.135f},   // scar-h
    { .163f, -.189f, .095f, .016f, -.077f, -.140f},   // aa-12
    { .115f, -.045f, .260f, .008f, -.010f, -.020f}    // tornado
};
static float handFront(int id) { return id == PISTOL || id >= 11 ? FR[id].front : FR[id].front - (id == 6 ? .160f : id == 7 ? .067f : id == 8 ? .115f : id == 1 ? .09f : id == 3 ? .12f : .15f); }
static float muzzleZ(int id) { return handFront(id) - FR[id].barrel; }
static P2 anchor(int id, int slot) {
    const Frame& f = FR[id];
    switch (slot) {
    case SL_SIGHT: return {(f.back + f.front) / 2, id == 3 ? .1f : .08f};
    case SL_MUZZLE: return {muzzleZ(id) - .03f, .018f};
    case SL_STOCK: return {f.back + .17f, -.01f};
    case SL_MAG: return {id == PISTOL ? .045f : f.magZ - .01f, id == 2 ? -.01f : id == 14 ? .072f : id == 20 ? .018f : id == 16 ? -.01f : -.11f};
    default: return {f.handZ, -.05f};
    }
}
// only = -1 desenha a arma toda; senao desenha apenas a peca daquele slot
// parafusos, pinos e textura da empunhadura (so no modelo detalhado)
static void fineDetails(int id) {
    if (!gunHi) return;
    const float b = FR[id].back;
    if (id != PISTOL) for (float z : {b - .025f, b - .10f, b - .175f}) for (float x : {-.0245f, .0245f}) {
        rlPushMatrix(); rlTranslatef(x, -.014f, z); rlRotatef(90, 0, 1, 0);
        ring(-.002f, .002f, 0, .0055f, .0022f, STEEL); tube(-.0012f, .0012f, 0, .0022f, DARK, 12); rlPopMatrix();
    }
    for (int row = 0; row < 12; row++) for (int col = 0; col < 4; col++) {
        float y = -.048f - row * .0072f, z = .0f + (-.028f - y) * .36f + col * .0085f;
        for (float x : {-.0176f, .0176f}) { rlPushMatrix(); rlTranslatef(x, y, z);
            shape({{.0022f,0},{0,.0022f},{-.0022f,0},{0,-.0022f}}, .001f, DARK, .0006f); rlPopMatrix(); }
    }
}
// disco/cilindro atravessado (pinos, botoes, seletor), nos dois lados da arma
static void pin(float z, float y, float halfWidth, float r, Col c) {
    for (float side : {-1.f, 1.f}) {
        rlPushMatrix(); rlTranslatef(side * halfWidth, y, z); rlRotatef(90, 0, 1, 0);
        tube(-.0018f, .0018f, 0, r, c, 16);
        ring(-.0026f, .0026f, 0, r * .78f, r * .45f, DARK);
        rlPopMatrix();
    }
}
// placa fina nas duas laterais
static void sidePlate(const std::vector<P2>& pts, float halfWidth, float thick, Col c) {
    for (float side : {-1.f, 1.f}) { rlPushMatrix(); rlTranslatef(side * halfWidth, 0, 0); shape(pts, thick, c, thick * .8f); rlPopMatrix(); }
}
static void rect(float z0, float z1, float y0, float y1, float halfWidth, float thick, Col c) {
    sidePlate({{z0,y0},{z1,y0},{z1,y1},{z0,y1}}, halfWidth, thick, c);
}
static void realParts(int id, Col body) {
    const Frame& f = FR[id];
    const float b = f.back, fr = f.front, hf = handFront(id), mz = muzzleZ(id), by = .018f;
    const Col edge = {body.r * 1.3f, body.g * 1.3f, body.b * 1.3f}, shade = {body.r * .6f, body.g * .6f, body.b * .6f};
    const Col silver = {.66f,.67f,.71f}, red = {.85f,.12f,.08f}, white = {.85f,.85f,.82f};
    ring(mz + .004f, mz - .0015f, by, f.barrelR * 1.05f, f.barrelR * .55f, STEEL);   // boca do cano
    tube(mz + .003f, mz + .0025f, by, f.barrelR * .55f, {.02f,.02f,.02f}, 24);
    if (id == PISTOL) {
        for (int i = 0; i < 5; i++) rect(-.105f - i * .008f, -.109f - i * .008f, .013f, .041f, .0176f, .0008f, DARK);   // serrilhado dianteiro
        rect(-.05f, -.095f, .02f, .038f, .0172f, .001f, silver);                        // janela com camara
        rect(-.03f, -.075f, -.004f, .004f, .0158f, .0022f, STEEL);                      // trava do ferrolho
        for (int i = 0; i < 4; i++) rect(-.085f - i * .011f, -.092f - i * .011f, -.02f, -.012f, .006f, .009f, METAL);   // trilho inferior
        pin(-.012f, -.004f, .0165f, .0045f, STEEL); pin(-.11f, -.002f, .0158f, .0035f, STEEL); pin(.004f, -.034f, .0165f, .004f, DARK);
        shape({{.036f,.026f},{.052f,.044f},{.058f,.038f},{.046f,.018f}}, .006f, METAL, .003f);   // cao
        for (float z : {.022f, -.146f}) tube(z, z - .003f, .05f, .0022f, white, 12);     // pontos da mira
        return;
    }
    // pinos e botoes da caixa
    pin(b - .014f, -.008f, .0222f, .0048f, STEEL);
    pin(fr + .055f, -.010f, .0222f, .0048f, STEEL);
    pin(-.052f, -.022f, .0222f, .0062f, METAL);                                          // retem do pente
    // seletor de tiro com marcas
    pin(.006f, -.012f, .0228f, .0062f, STEEL);
    sidePlate({{.006f,-.008f},{-.02f,-.012f},{-.02f,-.018f},{.006f,-.017f}}, .025f, .0018f, METAL);
    for (float side : {-1.f, 1.f}) { rlPushMatrix(); rlTranslatef(side * .023f, 0, 0);
        tube(.019f, .0165f, -.005f, .0018f, white, 10); tube(.016f, .0135f, -.022f, .0018f, red, 10); rlPopMatrix(); }
    // ferrolho aparente e defletor
    rect(b - .065f, b - .125f, .016f, .027f, .0262f, .0014f, silver);
    rect(b - .075f, b - .115f, .019f, .022f, .0276f, .0008f, STEEL);
    sidePlate({{b - .046f,.012f},{b - .058f,.012f},{b - .058f,.033f}}, .027f, .003f, body);
    // alavanca de manejo atras
    shape({{b + .012f,.044f},{b - .012f,.044f},{b - .012f,.034f},{b + .012f,.034f}}, .03f, METAL, .003f);
    rect(b + .012f, b + .004f, .032f, .046f, .031f, .003f, DARK);
    // vincos da caixa (quinas claras e sombras)
    rect(b - .002f, fr + .002f, .0325f, .0345f, .0245f, .0006f, edge);
    rect(b - .002f, fr + .002f, .0005f, .0025f, .0245f, .0006f, shade);
    sidePlate({{-.052f,-.034f},{-.058f,-.034f},{-.058f,-.008f},{-.052f,-.008f}}, .0218f, .001f, shade);
    // olhais da bandoleira
    for (float z : {b + .004f, hf + .014f}) for (float side : {-1.f, 1.f}) {
        rlPushMatrix(); rlTranslatef(side * .027f, -.006f, z); rlRotatef(90, 0, 1, 0); ring(-.0018f, .0018f, 0, .0095f, .0062f, STEEL); rlPopMatrix();
    }
    // aneis serrilhados no cano
    for (int i = 0; i < 5; i++) tube(hf - .004f - i * .005f, hf - .0065f - i * .005f, by, f.barrelR * (i % 2 ? 1.45f : 1.7f), METAL, 20);
    if (id == 0 || id == 4) {   // bloco e tubo de gas
        float zg = hf - f.barrelR - (hf - mz) * .42f;
        shape({{zg + .018f,by - .012f},{zg - .014f,by - .012f},{zg - .01f,by + .034f},{zg + .012f,by + .034f}}, .012f, METAL, .004f);
        tube(hf, zg, by + .026f, .0045f, STEEL, 16); pin(zg, by, .012f, .0032f, STEEL);
    }
    if (id <= 1 || id == 3 || id == 4) {   // encaixes laterais do guarda-mao
        int slots = id == 1 ? 3 : 5; float step = (fr - hf - .02f) / slots;
        for (int i = 0; i < slots; i++) { float z = fr - .012f - i * step;
            rect(z, z - step * .62f, -.012f, -.001f, .0232f, .0012f, {.03f,.03f,.035f});
            pin(z - step * .8f, -.0065f, .023f, .0028f, STEEL); }
    }
    if (id == 1) { sidePlate({{fr - .02f,.04f},{fr - .075f,.04f},{fr - .07f,.056f},{fr - .03f,.056f}}, .012f, .003f, METAL); }
    if (id == 2) {   // cartuchos presos na lateral e ranhuras da bomba
        for (int i = 0; i < 4; i++) { float z = b - .05f - i * .026f;
            for (float side : {-1.f, 1.f}) { rlPushMatrix(); rlTranslatef(side * .031f, 0, z); rlRotatef(90, 1, 0, 0);
                tube(-.022f, .026f, 0, .0085f, {.72f,.13f,.1f}, 18); tube(.026f, .036f, 0, .009f, {.78f,.62f,.22f}, 18); rlPopMatrix(); } }
        rect(b - .034f, b - .145f, -.008f, .012f, .0245f, .0022f, POLY);
        for (int i = 0; i < 6; i++) rect(fr - .045f - i * .017f, fr - .052f - i * .017f, -.036f, .002f, .0262f, .0012f, DARK);
    }
    if (id == 3) {   // ferrolho com bola e aneis da luneta
        for (float side : {-1.f, 1.f}) {   // alavanca do ferrolho com bola
            rlPushMatrix(); rlTranslatef(side * .022f, .018f, -.028f); rlRotatef(side * 90, 0, 1, 0); rlRotatef(38, 1, 0, 0);
            tube(0, .034f, 0, .0052f, silver, 16);
            for (int i = 0; i < 6; i++) { float t = -1 + i / 3.f, u = -1 + (i + 1) / 3.f;
                tube(.042f + t * .011f, .042f + u * .011f, 0, .011f * std::sqrt(std::max(.15f, 1 - (t + u) * (t + u) / 4)), METAL, 20); }
            rlPopMatrix(); }
        for (float z : {b - .02f, fr + .03f}) pin(z, .045f, .016f, .005f, STEEL);
    }
    if (id == 4) {   // fita de municao e bipe recolhido
        for (int i = 0; i < 9; i++) { float y = -.006f - i * .0135f, x = -.036f - std::sin(i * .35f) * .012f;
            rlPushMatrix(); rlTranslatef(x, y, -.13f);
            tube(.028f, -.014f, 0, .0058f, {.8f,.64f,.24f}, 16); tube(-.014f, -.03f, 0, .0036f, {.72f,.42f,.2f}, 14);
            shape({{.012f,.007f},{.002f,.007f},{.002f,-.007f},{.012f,-.007f}}, .007f, METAL, .002f); rlPopMatrix(); }
        for (float x : {-.014f, .014f}) { rlPushMatrix(); rlTranslatef(x, 0, 0); tube(hf - .03f, mz + .07f, -.012f, .0048f, STEEL, 14); tube(mz + .07f, mz + .055f, -.012f, .008f, DARK, 14); rlPopMatrix(); }
    }
    if (id == 6) {   // MP5: nervuras estampadas e retem em paleta
        for (float y : {.008f, .024f}) rect(b - .01f, fr + .02f, y, y + .002f, .0214f, .001f, edge);
        sidePlate({{-.066f,-.034f},{-.074f,-.034f},{-.078f,-.064f},{-.068f,-.064f}}, .006f, .009f, METAL);
        rect(fr - .02f, fr - .10f, .044f, .048f, .0098f, .0008f, {.03f,.03f,.03f});
    }
    if (id == 7) {   // MP40: rasgo do ferrolho e nervuras do alojamento do pente
        rect(b - .03f, b - .16f, .026f, .031f, .0248f, .0012f, {.03f,.03f,.03f});
        for (int i = 0; i < 3; i++) rect(fr + .048f - i * .016f, fr + .042f - i * .016f, -.046f, -.004f, .0184f, .0012f, STEEL);
    }
    if (id == 8) {   // UMP: trilho lateral e botao do ferrolho
        for (float z = fr - .006f; z > hf + .012f; z -= .012f) rect(z, z - .006f, -.004f, .008f, .0262f, .002f, METAL);
        pin(fr + .06f, .014f, .028f, .007f, METAL);
    }
    if (gunHi && id >= 6) {
        for (int k = 0; k < 7; ++k) {
            float zz = hf + .018f + k * .018f;
            rect(zz, zz - .008f, -.020f, -.016f, .0268f, .0008f, {.055f,.058f,.064f});
        }
        for (float zz : {b + .018f, fr - .018f}) {
            pin(zz, .010f, .0285f, .0026f, {.72f,.73f,.76f});
            pin(zz, -.025f, .0285f, .0021f, {.12f,.13f,.15f});
        }
        for (int k = 0; k < 5; ++k) {
            float yy = -.045f - k * .009f;
            shape({{hf + .045f,yy},{hf + .018f,yy - .004f},{hf + .021f,yy - .007f},{hf + .048f,yy - .003f}}, .0205f, {.10f,.105f,.115f}, .001f);
        }
    }
}
// nervuras e janelas do pente, textura da soleira
static void magDetails(int id, int type) {
    if (!gunHi || id == PISTOL || id == 2 || type == 2) return;
    if (id == 4) return;
    float bend = id == 0 ? .028f : id == 6 ? .034f : id == 7 ? 0.f : id == 10 ? .024f : id == 11 ? .008f : .014f;
    float len = (id == 1 ? .15f : id == 3 ? .065f : id == 6 ? .15f : id == 7 ? .18f : id == 11 ? .105f : .13f) * (type == 1 ? 1.45f : 1.f);
    const float z = FR[id].magZ;
    for (int i = 1; i < 8; i++) {
        float t = i / 8.f, y = -.03f - len * t, off = t < .5f ? bend * .4f * t * 2 : bend * .4f + bend * 1.2f * (t - .5f) * 2;
        rect(z + .014f - off, z - .02f - off, y, y - .0022f, .0142f, .0009f, STEEL);
        pin(z + .019f - off, y - .007f, .0138f, .0022f, {.75f,.6f,.25f});   // janelas com municao
    }
}
// ===== MP5, MP40 e UMP: contornos em pontos de uma foto lateral (u para a direita, v para baixo) =====
struct Ref { float u0, v0; };   // pixel que fica em z = 0 e altura do cano
static const float PX = .0016f;
static Ref refOf(int id) { return id == 7 ? Ref{258, 178} : Ref{228, 171}; }
static float Z(Ref r, float u) { return (u - r.u0) * PX; }
static float Y(Ref r, float v) { return (r.v0 - v) * PX + .018f; }
struct UV { float u, v; };
static void poly(Ref r, const std::vector<UV>& pts, float hw, Col c, float bevel = .005f) {
    std::vector<P2> out; for (const UV& q : pts) out.push_back({Z(r, q.u), Y(r, q.v)});
    shape(out, hw, c, bevel);
}
static void bar(Ref r, UV a, UV b, float thick, float hw, Col c) {   // haste entre dois pontos
    float du = b.u - a.u, dv = b.v - a.v, d = std::hypot(du, dv); if (d <= 0) return;
    float nu = -dv / d * thick / 2, nv = du / d * thick / 2;
    poly(r, {{a.u + nu, a.v + nv}, {b.u + nu, b.v + nv}, {b.u - nu, b.v - nv}, {a.u - nu, a.v - nv}}, hw, c, std::min(hw * .8f, .004f));
}
static void side(Ref r, const std::vector<UV>& pts, float x, float thick, Col c) {   // relevo nas duas laterais
    for (float s : {-1.f, 1.f}) { rlPushMatrix(); rlTranslatef(s * x, 0, 0); poly(r, pts, thick, c, thick * .8f); rlPopMatrix(); }
}
static void screw(Ref r, float u, float v, float x, float radius, Col c) { pin(Z(r, u), Y(r, v), x, radius * PX, c); }
static void hoop(Ref r, float u, float v, float outer, float inner, float width, Col c) {   // aro visto de lado
    rlPushMatrix(); rlTranslatef(0, Y(r, v), Z(r, u)); rlRotatef(90, 0, 1, 0); ring(-width, width, 0, outer * PX, inner * PX, c); rlPopMatrix();
}
static void aro(Ref r, float u, float v, float outer, float inner, float width, Col c) {   // aro de mira: olha-se por dentro
    ring(Z(r, u) - width, Z(r, u) + width, Y(r, v), outer * PX, inner * PX, c);
}
static void rod(Ref r, float u0, float u1, float v, float radius, Col c) { tube(Z(r, u1), Z(r, u0), Y(r, v), radius * PX, c, 20); }
static const Col PRETO = {.155f,.158f,.170f}, BLACK2 = {.115f,.118f,.128f}, CINZA = {.235f,.240f,.255f}, BLUED = {.175f,.180f,.200f};
static const Col BAKELITE = {.43f,.29f,.16f}, BAKEDARK = {.29f,.19f,.11f};

static void classicBody(int id, int camo) {
    const Ref r = refOf(id);
    const Col tint = camoColor(camo);
    if (id == 6) {   // MP5 (coronha retratil)
        const Col body = camo ? tint : PRETO, guard = camo ? Col{tint.r * .8f, tint.g * .8f, tint.b * .8f, tint.pat} : CINZA;
        rod(r, 45, 70, 171, 6.5f, BLUED); rod(r, 45, 51, 171, 8, BLACK2); rod(r, 55, 60, 171, 8, BLACK2);   // ressaltos da boca
        poly(r, {{64,161},{84,156},{84,181},{64,178}}, .014f, body, .006f);                     // bloco da massa de mira
        poly(r, {{67,162},{69,147},{79,147},{81,160}}, .008f, body, .003f);
        aro(r, 74, 133, 15, 12, .007f, body);                                                    // capuz da mira
        bar(r, {74,153}, {74,133}, 2.6f, .0016f, BLUED);
        rod(r, 78, 190, 150, 7.5f, body);                                                       // tubo de armar
        hoop(r, 82, 150, 8.5f, 4, .004f, BLACK2);
        side(r, {{112,147},{164,147},{164,151},{112,151}}, .0118f, .0008f, {.02f,.02f,.02f});   // rasgo da alavanca
        rlPushMatrix(); rlTranslatef(-.022f, 0, 0);
        poly(r, {{112,145},{126,144},{127,154},{113,155}}, .011f, BLACK2, .004f); rlPopMatrix();   // alavanca
        poly(r, {{82,160},{180,157},{180,184},{82,180}}, .025f, guard, .016f);                  // guarda-mao fino
        poly(r, {{96,178},{180,182},{180,197},{108,190}}, .024f, guard, .012f);
        side(r, {{94,170},{174,172},{174,175},{94,173}}, .025f, .0012f, BLACK2);
        side(r, {{104,184},{170,189},{170,191},{104,186}}, .0238f, .001f, BLACK2);
        poly(r, {{178,144},{282,140},{286,172},{178,172}}, .022f, body, .012f);                 // caixa estampada
        poly(r, {{190,142},{272,140},{276,143},{190,147}}, .012f, body, .002f);
        side(r, {{182,166},{282,164},{282,167},{182,169}}, .0222f, .0009f, CINZA);               // cordao de solda
        side(r, {{182,156},{204,156},{204,158},{182,158}}, .0222f, .0008f, CINZA);
        side(r, {{212,150},{244,149},{244,162},{212,163}}, .0218f, .0009f, BLACK2);             // janela de ejecao
        side(r, {{216,153},{238,152},{238,159},{216,160}}, .0226f, .0008f, {.52f,.53f,.57f});
        poly(r, {{168,171},{204,171},{202,198},{172,197}}, .019f, body, .005f);                 // alojamento do pente
        poly(r, {{202,171},{286,170},{276,193},{204,195}}, .0195f, body, .006f);                // caixa do gatilho
        poly(r, {{281,139},{291,140},{293,192},{282,194}}, .024f, body, .007f);                 // tampa traseira
        poly(r, {{248,143},{250,139},{272,139},{276,143}}, .012f, body, .002f);                 // base da alca de mira
        aro(r, 261, 133, 10.5f, 6.5f, .008f, BLACK2); screw(r, 261, 133, .0176f, 3.5f, CINZA);      // tambor com o furo virado para o olho
        for (UV q : {UV{190,180}, UV{214,182}, UV{270,178}, UV{286,160}, UV{178,150}}) screw(r, q.u, q.v, .0232f, 3.6f, CINZA);
        side(r, {{240,177},{260,183},{257,189},{238,182}}, .0212f, .0022f, BLUED); screw(r, 241, 179, .0212f, 5.5f, BLACK2);   // seletor SEF
        for (float s : {-1.f, 1.f}) { rlPushMatrix(); rlTranslatef(s * .0205f, 0, 0);
            poly(r, {{256,173},{261,173},{261,178},{256,178}}, .001f, {.85f,.12f,.08f}, .0004f);
            poly(r, {{264,180},{269,180},{269,185},{264,185}}, .001f, {.85f,.12f,.08f}, .0004f);
            poly(r, {{232,172},{237,172},{237,177},{232,177}}, .001f, {.85f,.85f,.82f}, .0004f); rlPopMatrix(); }
        side(r, {{198,194},{207,194},{209,212},{201,213}}, .007f, .006f, BLUED);                // retem em paleta
        bar(r, {208,194}, {212,222}, 5, .006f, body); bar(r, {212,222}, {240,224}, 5, .006f, body); bar(r, {240,224}, {250,208}, 5, .006f, body);
        bar(r, {228,194}, {224,206}, 4, .003f, BLUED); bar(r, {224,206}, {229,214}, 3.5f, .003f, BLUED);
        poly(r, {{242,192},{270,191},{286,226},{258,230}}, .018f, guard, .009f);                // empunhadura
        poly(r, {{258,228},{286,224},{299,262},{268,268}}, .019f, guard, .009f);
        poly(r, {{266,266},{298,260},{301,268},{270,274}}, .020f, BLACK2, .005f);
        if (gunHi) for (int row = 0; row < 10; row++) for (int c = 0; c < 4; c++)
            screw(r, 253 + row * 1.7f + c * 5.4f, 212 + row * 4.8f - c * 1.2f, .0184f, 1.3f, BLACK2);
        // Detalhes cosmeticos: linhas de molde e textura de borracha
        side(r, {{88,158},{108,158},{108,161},{88,161}}, .0255f, .0010f, CINZA);
        side(r, {{88,181},{112,181},{112,184},{88,184}}, .0248f, .0010f, BLACK2);
        side(r, {{184,144},{198,144},{198,147},{184,147}}, .0275f, .0010f, CINZA);
        side(r, {{250,164},{274,164},{274,167},{250,167}}, .0278f, .0010f, BLUED);
        for (int i = 0; i < 8; ++i) { float u = 260 + i * 3.0f;
            side(r, {{u,232},{u+2.0f,231},{u+7.0f,250},{u+5.0f,251}}, .0195f, .0008f, BLACK2); }
        screw(r, 290, 183, .024f, 2.5f, CINZA);
    } else if (id == 7) {   // MP40
        const Col steel = camo ? tint : BLUED, bake = BAKELITE;
        rod(r, 24, 126, 178, 5.5f, steel);                                                      // cano
        rod(r, 19, 36, 178, 8, CINZA); for (float u = 22; u < 34; u += 3.5f) rod(r, u, u + 1.6f, 178, 8.8f, BLACK2);   // porca serrilhada
        poly(r, {{26,171},{28,160},{36,160},{40,171}}, .006f, steel, .002f); aro(r, 31, 147, 9, 7, .004f, steel); bar(r, {31,162}, {31,147}, 2.6f, .0016f, steel);
        poly(r, {{56,184},{120,186},{124,194},{68,194}}, .008f, BLACK2, .003f);                 // apoio sob o cano
        poly(r, {{56,184},{66,184},{70,207},{62,206}}, .007f, BLACK2, .003f);
        rod(r, 96, 124, 178, 9.5f, steel); hoop(r, 100, 178, 11, 8, .004f, CINZA);
        rod(r, 122, 303, 176, 13.5f, steel);                                                    // receptor tubular
        hoop(r, 124, 176, 15, 11, .004f, BLACK2); hoop(r, 196, 176, 14.6f, 12, .003f, CINZA); hoop(r, 300, 176, 15.5f, 10, .004f, BLACK2);
        side(r, {{196,170},{268,170},{268,175},{196,175}}, .0214f, .0012f, {.02f,.02f,.02f});   // rasgo do ferrolho
        screw(r, 214, 173, .024f, 4, CINZA);
        poly(r, {{282,163},{285,154},{296,154},{298,163}}, .008f, steel, .002f);                // alca de mira
        poly(r, {{122,185},{162,185},{162,238},{122,238}}, .019f, steel, .004f);                // alojamento do pente
        for (float v = 199; v <= 225; v += 8.5f) side(r, {{126,v},{158,v},{158,v + 3.5f},{126,v + 3.5f}}, .019f, .0016f, CINZA);
        screw(r, 156, 232, .02f, 4.5f, CINZA);
        poly(r, {{160,187},{300,186},{300,200},{160,200}}, .020f, steel, .005f);                // armacao
        poly(r, {{166,199},{262,199},{254,222},{174,218}}, .0205f, bake, .010f);                // placa de baquelite
        poly(r, {{256,199},{300,199},{292,220},{254,222}}, .0195f, bake, .009f);
        side(r, {{178,206},{250,208},{250,212},{178,210}}, .021f, .001f, BAKEDARK);
        for (UV q : {UV{168,193}, UV{204,193}, UV{258,194}, UV{292,193}, UV{180,210}, UV{246,212}}) screw(r, q.u, q.v, .0214f, 3.6f, CINZA);
        screw(r, 301, 194, .023f, 11, steel); screw(r, 301, 194, .0255f, 5, CINZA);              // dobradica da coronha
        if (gunHi) {   // rebites, rosca do cano e ranhuras
            for (float u : {126.f, 158.f}) for (float v = 190; v <= 232; v += 14) screw(r, u, v, .0196f, 2.2f, CINZA);
            for (float u = 172; u <= 292; u += 24) screw(r, u, 189, .0206f, 2.0f, CINZA);
            for (float u = 138; u <= 186; u += 12) screw(r, u, 167, .021f, 2.0f, BLACK2);
            for (float u = 40; u < 54; u += 3) hoop(r, u, 178, 7.2f, 5.0f, .0012f, BLACK2);
            for (float u = 104; u < 122; u += 4) hoop(r, u, 178, 10.6f, 8.8f, .0012f, BLACK2);
            for (float u = 280; u < 298; u += 4) hoop(r, u, 176, 14.4f, 12.8f, .001f, CINZA);
        }
        bar(r, {232,221}, {233,244}, 4.5f, .005f, steel); bar(r, {233,244}, {258,246}, 4.5f, .005f, steel); bar(r, {258,246}, {265,232}, 4.5f, .005f, steel);
        bar(r, {248,222}, {245,232}, 4, .003f, CINZA); bar(r, {245,232}, {250,240}, 3.5f, .003f, CINZA);
        poly(r, {{258,218},{284,216},{296,246},{269,250}}, .0175f, bake, .010f);                // empunhadura
        poly(r, {{269,248},{296,244},{305,272},{279,278}}, .0185f, bake, .010f);
        poly(r, {{253,218},{261,218},{282,278},{274,278}}, .014f, steel, .003f);
        poly(r, {{282,215},{291,215},{310,270},{303,273}}, .012f, steel, .003f);
        for (float v = 228; v <= 266; v += 6.5f) side(r, {{266 + (v - 228) * .28f,v},{290 + (v - 228) * .28f,v - 3},{291 + (v - 228) * .28f,v},{267 + (v - 228) * .28f,v + 3}}, .0188f, .0009f, BAKEDARK);
        // Detalhes cosmeticos: acabamento metalico e relevo da empunhadura
        side(r, {{132,181},{154,181},{154,184},{132,184}}, .0205f, .0010f, CINZA);
        side(r, {{168,183},{190,183},{190,186},{168,186}}, .0210f, .0010f, BLACK2);
        side(r, {{224,190},{286,190},{286,193},{224,193}}, .0212f, .0010f, CINZA);
        for (int i = 0; i < 7; ++i) { float v = 207 + i * 5.2f;
            side(r, {{260+(v-207)*.22f,v},{286+(v-207)*.22f,v-2},{287+(v-207)*.22f,v+1},{261+(v-207)*.22f,v+3}}, .0202f, .0008f, BAKEDARK); }
        screw(r, 286, 211, .021f, 2.5f, CINZA);
    } else {   // Fuzis AR: tres silhuetas e acabamentos distintos
        const int variant = id - 9;
        const Col receiver = camo ? tint : (variant == 1 ? BLUED : PRETO);
        const Col furniture = camo ? Col{tint.r * .78f, tint.g * .78f, tint.b * .78f, tint.pat}
                                   : (variant == 1 ? BAKEDARK : BLACK2);
        // Cano, bloco frontal e guarda-mao longo.
        rod(r, -42, 76, 169, 5.4f, camo ? tint : BLUED);
        rod(r, -42, -28, 169, 8.0f, BLACK2);
        for (float u = -40; u < -28; u += 3.4f) rod(r, u, u + 1.3f, 169, 8.6f, BLACK2);
        poly(r, {{56,151},{162,149},{170,159},{166,185},{58,185}}, .024f, furniture, .009f);
        // Painel superior e trilho para acessorios.
        poly(r, {{55,143},{171,141},{174,150},{58,153}}, .012f, BLACK2, .003f);
        for (float u = 68; u <= 151; u += 8) side(r, {{u,139},{u + 5,139},{u + 5,144},{u,144}}, .012f, .0008f, CINZA);
        // Aberturas do guarda-mao; variam de acordo com o modelo.
        for (int k = 0; k < 7; ++k) {
            float u = 76 + k * 11.2f;
            if (variant == 1) {
                side(r, {{u,158},{u + 5,158},{u + 5,177},{u,177}}, .0245f, .0009f, BLACK2);
            } else {
                side(r, {{u,158},{u + 7,158},{u + 7,161},{u,161}}, .0245f, .0009f, BLACK2);
                side(r, {{u,173},{u + 7,173},{u + 7,176},{u,176}}, .0245f, .0009f, BLACK2);
            }
        }
        // Caixa superior/inferior com janela, pinos e seletores cosmeticos.
        poly(r, {{158,145},{285,143},{292,173},{161,178}}, .027f, receiver, .010f);
        poly(r, {{166,174},{291,173},{282,198},{177,198}}, .024f, furniture, .009f);
        side(r, {{195,151},{253,150},{253,161},{195,162}}, .0278f, .0011f, BLACK2);
        side(r, {{201,153},{248,153},{248,158},{201,158}}, .0286f, .0008f, {.48f,.50f,.53f});
        side(r, {{165,167},{281,166},{281,170},{165,171}}, .028f, .0010f, CINZA);
        for (UV q : {UV{174,157}, UV{185,181}, UV{267,179}, UV{280,157}, UV{160,169}})
            screw(r, q.u, q.v, .026f, 3.3f, CINZA);
        // Alca traseira e massa frontal.
        poly(r, {{267,140},{271,126},{285,126},{289,143}}, .012f, BLACK2, .003f);
        hoop(r, 278, 130, 8, 4.5f, .006f, BLACK2);
        poly(r, {{60,147},{72,146},{78,160},{63,162}}, .010f, BLACK2, .003f);
        poly(r, {{68,150},{76,150},{76,163},{68,163}}, .005f, CINZA, .001f);
        // Caixa do carregador, guarda-mato e empunhadura.
        poly(r, {{181,185},{220,186},{216,207},{184,205}}, .020f, receiver, .006f);
        bar(r, {215,194}, {218,216}, 5, .005f, receiver);
        bar(r, {218,216}, {245,217}, 5, .005f, receiver);
        bar(r, {245,217}, {251,202}, 5, .005f, receiver);
        poly(r, {{239,192},{264,190},{276,224},{249,229}}, .019f, furniture, .008f);
        poly(r, {{250,226},{277,222},{291,256},{264,263}}, .019f, furniture, .009f);
        for (float v = 232; v <= 254; v += 5.5f)
            side(r, {{258 + (v-232)*.28f,v},{279 + (v-232)*.28f,v-2},{280 + (v-232)*.28f,v+1},{259 + (v-232)*.28f,v+3}}, .0195f, .0008f, BLACK2);
        // Detalhes diferentes: M4 com trilho longo, Kastov com tampa marcada, RAM compacta.
        if (variant == 0) {
            side(r, {{168,136},{257,135},{257,139},{168,140}}, .028f, .001f, CINZA);
            for (int k = 0; k < 5; ++k) side(r, {{174.f+k*16.f,164.f},{186.f+k*16.f,164.f},{186.f+k*16.f,166.f},{174.f+k*16.f,166.f}}, .028f, .0007f, BLACK2);
        } else if (variant == 1) {
            poly(r, {{158,143},{276,141},{282,148},{163,151}}, .020f, BLUED, .005f);
            for (float u = 174; u <= 270; u += 16) screw(r, u, 146, .028f, 2.5f, CINZA);
            side(r, {{165,182},{204,182},{204,187},{165,187}}, .025f, .0009f, BAKELITE);
        } else {
            poly(r, {{72,148},{160,147},{166,183},{77,184}}, .025f, receiver, .008f);
            side(r, {{84,157},{151,157},{151,161},{84,161}}, .025f, .001f, CINZA);
            for (int k = 0; k < 6; ++k) side(r, {{87.f+k*10.f,169.f},{93.f+k*10.f,169.f},{93.f+k*10.f,175.f},{87.f+k*10.f,175.f}}, .025f, .0008f, BLACK2);
        }
        if (gunHi) {
            for (float u = 170; u <= 278; u += 18) screw(r, u, 174, .027f, 2.2f, {.72f,.73f,.76f});
            for (float u = 80; u <= 144; u += 16) screw(r, u, 181, .025f, 2.f, CINZA);
        }
    }
}
static void classicStock(int id) {
    const Ref r = refOf(id);
    if (id == 6) {   // MP5: duas hastes e soleira curva
        for (float x : {-.0185f, .0185f}) { rlPushMatrix(); rlTranslatef(x, 0, 0);
            rod(r, 286, 372, 154, 3.6f, BLUED); rod(r, 286, 372, 180, 3.6f, BLUED); rlPopMatrix(); }
        for (float u = 300; u < 352; u += 12) side(r, {{u,152},{u + 4,152},{u + 4,156},{u,156}}, .0242f, .0008f, {.02f,.02f,.02f});
        poly(r, {{368,146},{384,147},{384,185},{368,186}}, .023f, PRETO, .007f);
        poly(r, {{374,183},{386,183},{390,214},{379,217}}, .021f, PRETO, .007f);
        poly(r, {{382,146},{390,150},{390,184},{383,186}}, .024f, BLACK2, .004f);
        for (float v = 154; v <= 180; v += 6) side(r, {{385,v},{391,v},{391,v + 2.5f},{385,v + 2.5f}}, .0238f, .0009f, CINZA);
    } else if (id == 7) {   // MP40: coronha de arame
        for (float x : {-.0165f, .0165f}) { rlPushMatrix(); rlTranslatef(x, 0, 0);
            bar(r, {304,187}, {402,191}, 4.5f, .0032f, BLUED); bar(r, {304,201}, {402,197}, 4.5f, .0032f, BLUED); rlPopMatrix(); }
        bar(r, {398,194}, {412,194}, 9, .018f, BLUED);
        bar(r, {412,194}, {419,174}, 6, .020f, BLUED); bar(r, {419,174}, {424,171}, 5, .020f, BLUED);       // soleira curva
        bar(r, {412,194}, {417,222}, 6, .020f, BLUED); bar(r, {417,222}, {411,236}, 5.5f, .020f, BLUED);
        screw(r, 405, 194, .0215f, 4, CINZA);
    } else {   // coronha telescopica/compacta dos novos fuzis AR
        poly(r, {{280,143},{299,143},{303,183},{284,185}}, .023f, BLACK2, .006f);
        rod(r, 294, 366, 153, 4.2f, BLUED); rod(r, 294, 366, 177, 4.2f, BLUED);
        bar(r, {303,151}, {362,143}, 12, .012f, PRETO);
        bar(r, {303,178}, {362,184}, 12, .012f, PRETO);
        if (id == 10) {
            poly(r, {{348,143},{391,139},{402,169},{365,181}}, .024f, BAKEDARK, .010f);
            for (float v = 150; v <= 170; v += 6) side(r, {{365,v},{390,v-2},{391,v+1},{366,v+3}}, .022f, .001f, BLACK2);
        } else {
            poly(r, {{358,140},{400,132},{408,166},{367,177}}, .025f, PRETO, .009f);
            for (float v = 146; v <= 166; v += 5) side(r, {{370,v},{400,v-5},{401,v-2},{371,v+3}}, .023f, .001f, BLACK2);
        }
        screw(r, 299, 163, .024f, 5, CINZA);
    }
}
static void classicMag(int id, int type) {
    const Ref r = refOf(id);
    const float k = type == 1 ? 1.3f : 1.f;
    const Col c = type == 3 ? Col{.55f,.38f,.14f} : id == 8 ? Col{.19f,.195f,.21f} : id == 7 ? BLUED : id == 10 ? BLUED : PRETO;
    if (id == 6) {   // MP5: curvo
        static const UV front[6] = {{171,195},{168,218},{163,240},{156,262},{148,282},{139,300}};
        static const UV back[6] = {{199,195},{197,219},{193,243},{187,266},{179,288},{170,308}};
        auto V = [&](UV q) { return UV{q.u - (k - 1) * (q.v - 195) * .35f, 195 + (q.v - 195) * k}; };
        for (int i = 0; i < 5; i++) {
            poly(r, {V(front[i]), V(back[i]), V(back[i + 1]), V(front[i + 1])}, .0135f, c, .004f);
            bar(r, V({front[i].u + 9, front[i].v}), V({front[i + 1].u + 9, front[i + 1].v}), 3, .0142f, BLACK2);
            bar(r, V({back[i].u - 7, back[i].v}), V({back[i + 1].u - 7, back[i + 1].v}), 3, .0142f, BLACK2);
        }
        UV a = V(front[5]), b = V(back[5]);
        poly(r, {a, b, {b.u - 4, b.v + 8}, {a.u - 4, a.v + 8}}, .016f, BLACK2, .004f);
        for (int i = 1; i < 5; i++) { UV q = V({(front[i].u + back[i].u) / 2, (front[i].v + back[i].v) / 2}); screw(r, q.u, q.v, .0136f, 1.8f, {.7f,.56f,.24f}); }
    } else if (id == 7) {   // MP40: longo e reto
        auto V = [&](float v) { return 236 + (v - 236) * k; };
        poly(r, {{126,236},{157,236},{157,V(318)},{126,V(318)}}, .0135f, c, .004f);
        poly(r, {{124,V(316)},{159,V(316)},{159,V(325)},{124,V(325)}}, .016f, BLACK2, .003f);
        bar(r, {134,240}, {134,V(312)}, 3.5f, .0142f, BLACK2); bar(r, {149,240}, {149,V(312)}, 3.5f, .0142f, BLACK2);
        for (int i = 0; i < 6; i++) screw(r, 141.5f, V(248 + i * 11), .0137f, 2.2f, {.7f,.56f,.24f});
    } else {
        auto V = [&](float v) { return 194 + (v - 194) * k; };
        if (id == 10) { // carregador curvo do Kastov
            poly(r, {{168,194},{199,194},{198,V(236)},{192,V(274)},{177,V(308)},{151,V(303)},{162,V(266)},{165,V(230)}}, .016f, c, .006f);
            poly(r, {{151,V(300)},{177,V(305)},{174,V(314)},{148,V(310)}}, .018f, BLACK2, .004f);
            for (int i = 0; i < 7; ++i) side(r, {{166-i*1.2f,210+i*13.f},{194-i*.4f,210+i*13.f},{193-i*.4f,213+i*13.f},{165-i*1.2f,213+i*13.f}}, .015f, .0008f, BLACK2);
        } else {
            float bottom = id == 11 ? 282.f : 309.f;
            poly(r, {{177,194},{207,194},{207,V(bottom)},{177,V(bottom)}}, .015f, c, .005f);
            poly(r, {{174,V(bottom-3)},{210,V(bottom-3)},{210,V(bottom+6)},{174,V(bottom+6)}}, .017f, BLACK2, .003f);
            for (int i = 0; i < 7; ++i) {
                float v = 204 + i * (id == 11 ? 10.5f : 14.5f);
                side(r, {{181,V(v)},{202,V(v)},{202,V(v+3)},{181,V(v+3)}}, .0155f, .0008f, BLACK2);
            }
        }
        screw(r, 190, 201, .016f, 2.5f, CINZA);
    }
}
// ===================== ARSENAL NOVO (armas 12 a 21) =====================
// Mesmo sistema de coordenadas das fotos: u para a direita, v para baixo, cano em v = 171.
static const Col TAN = {.47f,.39f,.25f}, TANDARK = {.33f,.27f,.17f}, OLIVA = {.25f,.29f,.17f}, MADEIRA = {.42f,.23f,.10f},
    ACO = {.52f,.53f,.57f}, VERMELHO = {.78f,.13f,.09f}, LATAO = {.80f,.62f,.24f}, FURO = {.025f,.025f,.03f};
static void disco(Ref r, float u, float v, float rad, float hw, Col c) {   // disco visto de lado
    std::vector<UV> p; for (int i = 0; i < 16; i++) p.push_back({u + std::cos(i * .3927f) * rad, v + std::sin(i * .3927f) * rad});
    poly(r, p, hw, c, std::min(hw * .5f, .006f));
}
static void punho(Ref r, Col grip, Col frame) {   // empunhadura + gatilho (mao direita)
    bar(r, {210,192}, {214,217}, 5, .005f, frame); bar(r, {214,217}, {243,218}, 5, .005f, frame); bar(r, {243,218}, {251,200}, 5, .005f, frame);
    bar(r, {227,194}, {224,205}, 4, .003f, ACO); bar(r, {224,205}, {229,212}, 3.5f, .003f, ACO);
    poly(r, {{238,191},{265,190},{277,224},{250,229}}, .019f, grip, .008f);
    poly(r, {{251,226},{278,222},{292,257},{265,264}}, .019f, grip, .009f);
    for (float v = 233; v <= 253; v += 5) side(r, {{258 + (v - 233) * .4f, v},{276 + (v - 233) * .4f, v - 3},{277 + (v - 233) * .4f, v},{259 + (v - 233) * .4f, v + 3}}, .019f, .0009f, BLACK2);
}
static void trilho(Ref r, float u0, float u1, float v, Col c) {   // trilho picatinny
    poly(r, {{u0, v},{u1, v},{u1, v + 5},{u0, v + 5}}, .010f, BLACK2, .001f);
    for (float u = u0 + 2; u < u1 - 5; u += 9) poly(r, {{u, v - 4},{u + 5, v - 4},{u + 5, v},{u, v}}, .012f, c, .001f);
}
static void massa(Ref r, float u, float vBase) {   // massa de mira com protetores, ponta em v = 121
    poly(r, {{u - 9, vBase},{u - 5, 128},{u + 5, 128},{u + 9, vBase}}, .008f, BLACK2, .002f);
    bar(r, {u, 132}, {u, 121}, 2.4f, .0016f, ACO);
    for (float x : {-.009f, .009f}) { rlPushMatrix(); rlTranslatef(x, 0, 0); bar(r, {u - 2, 134}, {u + 2, 119}, 3, .0018f, BLACK2); rlPopMatrix(); }
}
static void bipe(Ref r, float u, float v, float len) {   // bipe recolhido
    for (float x : {-.017f, .017f}) { rlPushMatrix(); rlTranslatef(x, 0, 0);
        bar(r, {u, v}, {u + len, v + 9}, 5, .004f, BLUED); bar(r, {u + len, v + 9}, {u + len + 12, v + 10}, 9, .005f, BLACK2); rlPopMatrix(); }
    screw(r, u, v, .02f, 5, ACO);
}
// ===================== UMP, M4A1 E RAM-7 REFEITAS =====================
static void cabo(Ref r, Col grip, Col frame) {   // empunhadura A2 com ressalto para o dedo + gatilho
    bar(r, {208,190}, {212,215}, 4.5f, .0045f, frame); bar(r, {212,215}, {244,218}, 4.5f, .0045f, frame); bar(r, {244,218}, {252,196}, 4.5f, .0045f, frame);
    bar(r, {229,190}, {226,201}, 4, .003f, BLACK2); bar(r, {226,201}, {231,209}, 3.5f, .003f, BLACK2);
    poly(r, {{242,187},{268,186},{277,220},{252,224}}, .018f, grip, .009f);
    poly(r, {{252,222},{277,218},{291,260},{266,266}}, .019f, grip, .010f);
    poly(r, {{248,221},{254,214},{257,228}}, .012f, grip, .004f);
    for (float v = 232; v <= 254; v += 5.5f) side(r, {{262 + (v - 232) * .38f, v},{276 + (v - 232) * .38f, v - 3},{277 + (v - 232) * .38f, v - 1},{263 + (v - 232) * .38f, v + 2}}, .0188f, .0008f, BLACK2);
    screw(r, 276, 254, .0195f, 3, CINZA);
}
static void m4Body(int camo, bool semAlca) {
    const Ref r = {228, 171};
    const Col tint = camoColor(camo);
    const Col up = camo ? tint : BLUED, low = camo ? tint : PRETO,
        fur = camo ? Col{tint.r * .8f, tint.g * .8f, tint.b * .8f, tint.pat} : BLACK2;
    // cano 14,5" com o rebaixo do lanca-granadas e quebra-chama "gaiola"
    rod(r, -28, 60, 171, 5.2f, BLUED); rod(r, -6, 6, 171, 4.2f, BLUED); rod(r, 8, 34, 171, 6.2f, BLUED);
    ring(Z(r, -20), Z(r, -43), Y(r, 171), 8 * PX, 4.6f * PX, BLACK2);
    rod(r, -30, -18, 171, 6.5f, BLACK2);
    for (int i = 0; i < 6; i++) { float a = i * 1.0472f; rlPushMatrix(); rlTranslatef(std::cos(a) * 7.6f * PX, std::sin(a) * 7.6f * PX, 0);
        tube(Z(r, -23), Z(r, -40), Y(r, 171), 1.5f * PX, FURO, 8); rlPopMatrix(); }
    // bloco triangular da massa de mira (A2)
    poly(r, {{38,160},{62,160},{52,134},{46,134}}, .007f, BLACK2, .002f);
    poly(r, {{38,160},{62,160},{64,180},{40,180}}, .012f, BLACK2, .004f);
    massa(r, 49, 136);
    poly(r, {{44,180},{62,180},{60,187},{48,187}}, .005f, BLACK2, .001f);
    hoop(r, 54, 190, 6, 3.5f, .003f, ACO);
    screw(r, 45, 171, .013f, 2.5f, ACO); screw(r, 57, 171, .013f, 2.5f, ACO);
    // guarda-mao redondo com aneis e aberturas
    tube(Z(r, 140), Z(r, 64), Y(r, 171), 16 * PX, fur, 18);
    for (float u = 68; u < 138; u += 8) hoop(r, u, 171, 16.9f, 15.4f, .0022f, fur);
    hoop(r, 63, 171, 17, 9, .0035f, ACO);
    for (float u = 72; u < 132; u += 12) { side(r, {{u,159},{u + 6,159},{u + 6,163},{u,163}}, 14.4f * PX, .0012f, FURO); side(r, {{u,179},{u + 6,179},{u + 6,183},{u,183}}, 14.4f * PX, .0012f, FURO); }
    side(r, {{66,170},{139,170},{139,172},{66,172}}, 16.2f * PX, .0006f, FURO);
    rod(r, 140, 150, 171, 18, BLACK2); hoop(r, 143, 171, 19.5f, 16, .002f, CINZA);   // anel delta
    // caixa superior
    poly(r, {{149,148},{286,146},{292,154},{292,174},{149,174}}, .023f, up, .009f);
    trilho(r, 150, 288, 141, CINZA);
    side(r, {{188,155},{234,154},{234,168},{188,169}}, .0232f, .0009f, camo ? fur : PRETO);     // tampa da janela
    side(r, {{192,159},{229,158},{229,164},{192,165}}, .0238f, .0006f, CINZA);
    bar(r, {188,170}, {234,169}, 2, .0238f, BLACK2);
    poly(r, {{236,152},{248,162},{236,170}}, .027f, up, .004f);                                 // defletor
    disco(r, 266, 162, 7.5f, .029f, BLACK2); screw(r, 266, 162, .030f, 4.5f, ACO);               // assistente de ferrolho
    poly(r, {{284,143},{304,143},{304,151},{288,152}}, .015f, BLACK2, .003f);                    // alavanca de manejo
    // caixa inferior com o bocal do carregador
    poly(r, {{150,173},{292,173},{288,188},{152,188}}, .021f, low, .006f);
    poly(r, {{168,185},{214,185},{216,209},{170,212}}, .020f, low, .006f);
    side(r, {{172,192},{210,192},{211,195},{172,196}}, .0205f, .0008f, CINZA);
    poly(r, {{212,186},{256,186},{248,194},{214,194}}, .017f, low, .004f);
    screw(r, 158, 178, .022f, 4.5f, ACO); screw(r, 278, 178, .022f, 4.5f, ACO);                  // pinos de desmontagem
    screw(r, 250, 180, .022f, 3.5f, BLACK2); side(r, {{236,178},{252,178},{252,182},{236,182}}, .0232f, .001f, BLACK2);   // seletor
    screw(r, 219, 183, .0235f, 4, BLACK2); side(r, {{212,171},{219,171},{219,180},{212,180}}, .0238f, .0012f, BLACK2);
    for (float s : {-1.f, 1.f}) { rlPushMatrix(); rlTranslatef(s * .0216f, 0, 0);
        poly(r, {{256,181},{260,181},{260,185},{256,185}}, .0008f, VERMELHO, .0004f); rlPopMatrix(); }
    if (!semAlca) {   // alca de transporte com a mira traseira (some quando voce coloca uma luneta)
        poly(r, {{186,141},{198,130},{210,132},{204,142}}, .010f, up, .003f);
        poly(r, {{198,130},{262,130},{262,136},{204,136}}, .009f, up, .002f);
        poly(r, {{252,132},{284,129},{288,142},{256,142}}, .012f, up, .004f);
        for (float x : {-.008f, .008f}) { rlPushMatrix(); rlTranslatef(x, 0, 0); poly(r, {{264,130},{268,116},{280,116},{284,130}}, .0022f, BLACK2, .001f); rlPopMatrix(); }
        aro(r, 274, 121, 5.2f, 3.2f, .004f, BLACK2);
        disco(r, 268, 137, 5, .017f, BLACK2); screw(r, 268, 137, .018f, 2.5f, ACO);
    }
    cabo(r, fur, low);
}
static void m4Stock() {   // tubo do amortecedor + coronha retratil M4
    const Ref r = {228, 171};
    rod(r, 291, 372, 161, 8.5f, BLUED); hoop(r, 296, 161, 12.5f, 8, .003f, BLACK2);
    for (float u = 312; u < 340; u += 8) side(r, {{u,167},{u + 4,167},{u + 4,170},{u,170}}, 7 * PX, .0009f, FURO);
    poly(r, {{320,151},{394,149},{396,172},{320,172}}, .019f, BLACK2, .009f);
    poly(r, {{338,170},{396,170},{399,205},{378,206}}, .015f, BLACK2, .006f);
    poly(r, {{394,147},{405,149},{408,207},{397,208}}, .021f, BLACK2, .005f);
    for (float v = 156; v < 204; v += 7) side(r, {{399,v},{406,v},{406,v + 3},{399,v + 3}}, .0212f, .0008f, CINZA);
    side(r, {{362,178},{388,178},{388,193},{378,193}}, .0155f, .0009f, FURO);
    bar(r, {330,174}, {356,180}, 4, .006f, CINZA); screw(r, 372, 160, .020f, 3.5f, ACO);
}
static void m4Mag(int type) {   // carregador STANAG curvo de 30
    const Ref r = {228, 171};
    const float k = type == 1 ? 1.32f : 1.f;
    const Col c = type == 3 ? Col{.55f,.38f,.14f} : Col{.27f,.28f,.30f};
    const float len[5] = {0, 24, 48, 72, 96}, off[5] = {0, 1, 4, 10, 18};
    for (int i = 0; i < 4; i++) {
        float v0 = 204 + len[i] * k, v1 = 204 + len[i + 1] * k, a = off[i] * k, b = off[i + 1] * k;
        poly(r, {{174 - a,v0},{208 - a,v0},{208 - b,v1},{174 - b,v1}}, .013f, c, .004f);
        for (float x : {.22f, .5f, .78f}) bar(r, {174 - a + 34 * x, v0}, {174 - b + 34 * x, v1}, 2.6f, .0137f, BLACK2);
    }
    const float e = 204 + 96 * k, a = off[4] * k;
    poly(r, {{171 - a,e - 1},{209 - a,e - 3},{207 - a,e + 7},{170 - a,e + 9}}, .016f, BLACK2, .003f);
}
static void ramBody(int camo) {   // bullpup no estilo Tavor: corpo anguloso, pente atras da mao
    const Ref r = {228, 171};
    const Col tint = camoColor(camo);
    const Col body = camo ? tint : Col{.20f,.205f,.22f}, alt = camo ? Col{tint.r * .78f, tint.g * .78f, tint.b * .78f, tint.pat} : BLACK2;
    rod(r, 50, 110, 171, 5.5f, BLUED); rod(r, 50, 76, 171, 7.5f, BLACK2);                       // cano e quebra-chama
    for (float u = 54; u < 74; u += 7) hoop(r, u, 171, 8.2f, 6, .0016f, FURO);
    poly(r, {{100,160},{128,144},{205,141},{205,192},{124,192},{100,178}}, .025f, body, .012f);   // frente inclinada
    poly(r, {{203,141},{300,141},{300,192},{203,192}}, .027f, body, .010f);
    poly(r, {{298,139},{372,139},{402,150},{298,160}}, .027f, body, .012f);                      // apoio do rosto
    poly(r, {{298,155},{402,149},{408,206},{352,208}}, .028f, body, .014f);                      // traseira
    poly(r, {{298,160},{352,160},{352,196},{298,192}}, .024f, alt, .006f);                       // alojamento do pente
    poly(r, {{398,147},{414,152},{418,208},{406,212}}, .031f, BLACK2, .008f);                    // soleira de borracha
    for (float v = 158; v < 204; v += 7) side(r, {{408,v},{416,v + 1},{416,v + 4},{408,v + 3}}, .0312f, .0008f, CINZA);
    // guarda-mato grande que protege a mao inteira
    poly(r, {{180,190},{196,190},{222,252},{206,255}}, .014f, alt, .006f);
    poly(r, {{206,247},{276,250},{278,260},{212,258}}, .014f, alt, .004f);
    bar(r, {229,192}, {225,203}, 4, .003f, ACO); bar(r, {225,203}, {231,212}, 3.5f, .003f, ACO);
    poly(r, {{239,190},{266,190},{274,222},{248,226}}, .018f, alt, .008f);
    poly(r, {{248,223},{274,219},{285,252},{260,254}}, .019f, alt, .009f);
    for (float v = 228; v <= 246; v += 6) side(r, {{256 + (v - 228) * .3f,v},{272 + (v - 228) * .3f,v - 2},{273 + (v - 228) * .3f,v + 1},{257 + (v - 228) * .3f,v + 3}}, .0192f, .0008f, CINZA);
    // vincos, janela de ejecao e detalhes
    side(r, {{130,164},{296,160},{296,163},{130,167}}, .0278f, .001f, CINZA);
    side(r, {{124,186},{196,182},{196,185},{124,189}}, .0262f, .001f, FURO);
    for (float u = 136; u < 186; u += 13) side(r, {{u + 5,149},{u + 11,149},{u + 6,159},{u,159}}, .0256f, .001f, FURO);
    side(r, {{318,166},{360,164},{360,178},{318,180}}, .0282f, .001f, ACO);
    side(r, {{322,169},{352,167},{352,174},{322,176}}, .029f, .0008f, FURO);
    bar(r, {142,142}, {162,142}, 5, .004f, ACO); disco(r, 140, 146, 4.5f, .029f, BLACK2);        // alavanca de manejo
    side(r, {{262,175},{282,171},{284,176},{264,180}}, .029f, .0015f, ACO); screw(r, 263, 177, .029f, 4, BLACK2);   // seletor
    trilho(r, 132, 330, 134, CINZA); massa(r, 146, 142);
    poly(r, {{292,134},{298,124},{312,124},{316,134}}, .012f, BLACK2, .003f);
    for (UV q : {UV{122,174}, UV{212,182}, UV{294,152}, UV{384,190}, UV{386,158}}) screw(r, q.u, q.v, .029f, 3.6f, ACO);
}
static void ramMag(int type) {
    const Ref r = {228, 171};
    const float k = type == 1 ? 1.32f : 1.f, e = 190 + 100 * k;
    const Col c = type == 3 ? Col{.55f,.38f,.14f} : PRETO;
    poly(r, {{308,190},{342,192},{338,(e + 192) / 2},{303,(e + 190) / 2}}, .014f, c, .005f);
    poly(r, {{303,(e + 190) / 2},{338,(e + 192) / 2},{329,e},{293,e - 4}}, .014f, c, .005f);
    poly(r, {{290,e - 5},{332,e - 1},{330,e + 7},{289,e + 3}}, .017f, BLACK2, .003f);
    for (float x : {314.f, 330.f}) bar(r, {x,198}, {x - 12,e - 8}, 3, .0147f, BLACK2);
}
static void umpBody(int camo) {   // UMP .45 tatica: trilho inteiro, guarda-mao com trilhos, miras rebativeis
    const Ref r = {228, 171};
    const Col tint = camoColor(camo);
    const Col body = camo ? tint : Col{.17f,.175f,.19f}, low = camo ? Col{tint.r * .8f, tint.g * .8f, tint.b * .8f, tint.pat} : BLACK2;
    rod(r, 30, 58, 171, 6.5f, BLUED); rod(r, 30, 40, 171, 8.5f, BLACK2); hoop(r, 33, 171, 9, 5, .002f, ACO);
    poly(r, {{52,148},{66,141},{150,141},{150,184},{68,184},{52,170}}, .026f, body, .010f);      // guarda-mao
    for (float u = 72; u < 142; u += 17) side(r, {{u,156},{u + 11,156},{u + 11,166},{u,166}}, .0264f, .001f, FURO);
    for (float u = 62; u < 146; u += 8) side(r, {{u,170},{u + 5,170},{u + 5,179},{u,179}}, .027f, .0022f, BLACK2);   // trilho lateral
    for (float u = 72; u < 126; u += 9) poly(r, {{u,187},{u + 5,187},{u + 5,192},{u,192}}, .012f, BLACK2, .001f);
    poly(r, {{68,183},{130,183},{130,188},{68,188}}, .010f, BLACK2, .001f);
    poly(r, {{148,141},{284,141},{294,150},{294,174},{148,174}}, .028f, body, .010f);            // caixa superior
    trilho(r, 58, 290, 134, CINZA);
    side(r, {{180,150},{236,149},{236,163},{180,164}}, .0282f, .001f, FURO);
    side(r, {{186,153},{228,152},{228,159},{186,160}}, .029f, .0008f, ACO);
    side(r, {{152,169},{290,167},{290,170},{152,172}}, .0286f, .001f, CINZA);
    side(r, {{100,145},{146,145},{142,150},{100,150}}, .027f, .0012f, FURO);                     // rasgo da alavanca
    rlPushMatrix(); rlTranslatef(-.031f, 0, 0); poly(r, {{104,142},{118,142},{116,153},{106,153}}, .006f, BLACK2, .002f); rlPopMatrix();
    poly(r, {{132,173},{182,173},{180,196},{134,198}}, .022f, low, .006f);                       // bocal do pente
    poly(r, {{180,173},{294,173},{284,192},{190,194}}, .021f, low, .006f);
    side(r, {{183,183},{193,183},{197,200},{188,201}}, .0215f, .0025f, BLACK2);                  // retem em paleta
    cabo(r, low, body);
    screw(r, 262, 181, .023f, 4.5f, BLACK2); side(r, {{250,178},{264,178},{264,182},{250,182}}, .024f, .001f, ACO);
    for (float s : {-1.f, 1.f}) { rlPushMatrix(); rlTranslatef(s * .0222f, 0, 0);
        poly(r, {{270,177},{274,177},{274,181},{270,181}}, .001f, VERMELHO, .0004f);
        poly(r, {{256,188},{260,188},{260,192},{256,192}}, .001f, {.85f,.85f,.82f}, .0004f); rlPopMatrix(); }
    for (UV q : {UV{158,178}, UV{286,178}, UV{156,148}, UV{282,148}, UV{66,150}}) screw(r, q.u, q.v, .0285f, 3.4f, ACO);
    massa(r, 72, 136);
    poly(r, {{264,134},{268,126},{284,126},{288,134}}, .012f, BLACK2, .003f);
    for (float x : {-.007f, .007f}) { rlPushMatrix(); rlTranslatef(x, 0, 0); poly(r, {{270,127},{272,116},{280,116},{282,127}}, .002f, BLACK2, .001f); rlPopMatrix(); }
    aro(r, 276, 121, 5.2f, 3.2f, .004f, BLACK2);
}
static void umpStock() {   // coronha lateral vazada
    const Ref r = {228, 171};
    poly(r, {{293,146},{308,146},{308,186},{293,186}}, .022f, BLACK2, .006f); screw(r, 300, 165, .024f, 5.5f, ACO);
    poly(r, {{306,146},{398,142},{398,157},{306,160}}, .014f, PRETO, .006f);
    poly(r, {{330,137},{384,135},{390,144},{326,146}}, .016f, BLACK2, .005f);                    // apoio do rosto
    bar(r, {308,178}, {392,202}, 11, .012f, PRETO); bar(r, {318,172}, {352,157}, 7, .010f, PRETO);
    poly(r, {{384,142},{402,142},{406,208},{388,208}}, .019f, PRETO, .006f);
    poly(r, {{401,140},{410,142},{413,210},{405,210}}, .022f, BLACK2, .004f);
    for (float v = 150; v < 204; v += 8) side(r, {{404,v},{412,v},{412,v + 3},{404,v + 3}}, .0222f, .0008f, CINZA);
}
static void umpMag(int type) {   // pente .45 reto, com janelas
    const Ref r = {228, 171};
    const float k = type == 1 ? 1.32f : 1.f, e = 195 + 112 * k;
    const Col c = type == 3 ? Col{.55f,.38f,.14f} : Col{.22f,.225f,.24f};
    poly(r, {{140,195},{175,195},{161,e},{126,e - 2}}, .015f, c, .005f);
    poly(r, {{123,e - 3},{163,e - 1},{161,e + 8},{122,e + 6}}, .018f, BLACK2, .004f);
    bar(r, {166,200}, {153,e - 8}, 3, .0156f, BLACK2); bar(r, {148,200}, {134,e - 8}, 3, .0156f, BLACK2);
    for (int i = 0; i < 7; i++) screw(r, 156 - i * 1.7f * k, 214 + i * 13.5f * k, .0153f, 2.6f, {.75f,.6f,.25f});
}
// ===================== PECAS NOVAS: BOCAS, MIRAS E CORONHAS =====================
static void newMuzzle(int a, float mz, float by, float r) {
    if (a == 4) {   // silenciador pesado octogonal
        tube(mz, mz - .165f, by, r * 2.7f, TANDARK, 8);
        for (int i = 0; i < 6; i++) tube(mz - .02f - i * .024f, mz - .028f - i * .024f, by, r * 2.85f, BLACK2, 8);
        ring(mz - .165f, mz - .175f, by, r * 2.4f, r * .8f, ACO);
    } else {        // oculta-chama de tres pontas
        tube(mz, mz - .018f, by, r * 1.7f, ACO, 16);
        for (int i = 0; i < 3; i++) { float ang = 1.5708f + i * 2.0944f;
            rlPushMatrix(); rlTranslatef(std::cos(ang) * r * 1.35f, std::sin(ang) * r * 1.35f, 0); tube(mz - .016f, mz - .072f, by, r * .42f, BLACK2, 8); rlPopMatrix(); }
        ring(mz - .06f, mz - .07f, by, r * 2.0f, r * 1.3f, BLACK2);
    }
}
static void newStockPart(int a, float b, Col furn) {
    if (a == 4) {   // tatica: tubo, corpo triangular e apoio de rosto
        tube(b, b + .10f, .018f, .013f, BLUED);
        shape({{b + .07f,.038f},{b + .22f,.034f},{b + .22f,.012f},{b + .07f,.008f}}, .019f, furn, .007f);
        shape({{b + .10f,.052f},{b + .19f,.052f},{b + .20f,.036f},{b + .09f,.036f}}, .015f, TAN, .005f);
        shape({{b + .085f,.010f},{b + .11f,.010f},{b + .215f,-.070f},{b + .19f,-.078f}}, .012f, furn, .005f);
        shape({{b + .215f,.040f},{b + .24f,.038f},{b + .244f,-.085f},{b + .212f,-.082f}}, .020f, BLACK2, .005f);
        for (float x : {-.0205f, .0205f}) { rlPushMatrix(); rlTranslatef(x, 0, 0); tube(b + .13f, b + .15f, .023f, .006f, VERMELHO, 10); rlPopMatrix(); }
    } else {        // esqueleto: armacao fina de metal
        const Col m = ACO;
        shape({{b,.034f},{b + .24f,.030f},{b + .24f,.018f},{b,.022f}}, .007f, m, .002f);
        shape({{b,.000f},{b + .02f,.004f},{b + .235f,-.074f},{b + .22f,-.084f}}, .007f, m, .002f);
        shape({{b + .11f,.024f},{b + .125f,.024f},{b + .15f,-.040f},{b + .135f,-.042f}}, .005f, m, .0015f);
        shape({{b + .08f,.050f},{b + .17f,.050f},{b + .18f,.032f},{b + .07f,.034f}}, .012f, furn, .004f);
        shape({{b + .225f,.036f},{b + .248f,.034f},{b + .248f,-.090f},{b + .222f,-.086f}}, .017f, BLACK2, .004f);
    }
}
// centro da lente acima do topo da arma para as miras novas (6 a 12)
static const float LENTE[7] = {.030f, .040f, .042f, .042f, .048f, .044f, .034f};
static void newSight(int a, float z, float y) {
    const float c = y + LENTE[a - 6];
    auto base = [&](float len, float hw, Col col) { shape({{z + len,y},{z - len,y},{z - len * .9f,y + .011f},{z + len * .9f,y + .011f}}, hw, col, .002f); };
    auto post = [&](float x, float z0, float z1, float y0, float y1, float t, Col col) { rlPushMatrix(); rlTranslatef(x, 0, 0);
        shape({{z0,y0},{z1,y0},{z1,y1},{z0,y1}}, t, col, .001f); rlPopMatrix(); };
    if (a == 6) {          // micro tubo verde
        base(.022f, .012f, BLACK2); post(0, z + .008f, z - .008f, y + .008f, c - .017f, .007f, BLACK2);
        ring(z + .022f, z - .022f, c, .021f, .017f, OLIVA); ring(z - .016f, z - .024f, c, .023f, .017f, {.15f,.75f,.3f});
        glass(z - .02f, c, .017f, .017f, true); tube(z + .004f, z - .006f, c + .022f, .004f, ACO, 8);
    } else if (a == 7) {   // delta ambar: moldura triangular
        base(.034f, .018f, TANDARK);
        for (float s : {-1.f, 1.f}) { rlPushMatrix(); rlTranslatef(s * .014f, c - .006f, z); rlRotatef(s * 24, 0, 0, 1);
            shape({{.012f,-.030f},{-.012f,-.030f},{-.008f,.036f},{.008f,.036f}}, .0028f, TAN, .001f); rlPopMatrix(); }
        post(0, z + .01f, z - .01f, c + .026f, c + .034f, .008f, TAN);
        post(0, z + .002f, z - .002f, y + .010f, c - .022f, .018f, {.9f,.55f,.08f});
    } else if (a == 8) {   // holografica quadrada ciano
        base(.046f, .028f, BLACK2);
        for (float x : {-.027f, .027f}) post(x, z + .012f, z - .03f, y + .01f, c + .024f, .003f, BLUED);
        post(0, z + .012f, z - .03f, c + .022f, c + .028f, .030f, BLUED);
        for (float x : {-.031f, .031f}) post(x, z + .006f, z - .022f, c + .002f, c + .008f, .0012f, {.05f,.85f,.95f});
        post(0, z + .045f, z + .022f, y + .01f, y + .022f, .022f, ACO);
        glass(z - .02f, c, .024f, .021f, false);
    } else if (a == 9) {   // tubo grande roxo
        base(.04f, .016f, BLUED);
        for (float zz : {z + .022f, z - .022f}) post(0, zz + .007f, zz - .007f, y + .008f, c - .026f, .010f, BLUED);
        ring(z + .045f, z - .045f, c, .030f, .026f, BLACK2);
        ring(z - .042f, z - .056f, c, .033f, .026f, {.45f,.15f,.75f}); ring(z + .056f, z + .042f, c, .032f, .026f, {.45f,.15f,.75f});
        glass(z - .05f, c, .026f, .026f, true); tube(z + .006f, z - .012f, c + .034f, .007f, ACO, 12);
    } else if (a == 10) {  // termica: caixa grande com tela
        base(.05f, .022f, OLIVA);
        for (float x : {-.029f, .029f}) post(x, z + .05f, z - .04f, y + .01f, c + .022f, .006f, OLIVA);
        post(0, z + .05f, z - .04f, c + .023f, c + .034f, .035f, OLIVA);
        post(0, z + .05f, z - .04f, y + .01f, c - .023f, .035f, OLIVA);
        for (float x : {-.0355f, .0355f}) { post(x, z + .02f, z - .02f, c - .008f, c + .012f, .001f, {.95f,.45f,.08f}); }
        tube(z - .04f, z - .075f, c + .030f, .009f, BLACK2, 12); tube(z - .076f, z - .078f, c + .030f, .007f, {.95f,.35f,.1f}, 12);
        glass(z - .03f, c, .023f, .022f, false);
    } else if (a == 11) {  // ACO 6X: luneta longa e clara
        for (float zz : {z + .04f, z - .05f}) post(0, zz + .009f, zz - .009f, y, c - .016f, .010f, ACO);
        tube(z + .09f, z - .10f, c, .018f, TAN, 24); tube(z - .10f, z - .165f, c, .030f, TAN, 24); tube(z + .09f, z + .13f, c, .025f, TAN, 24);
        ring(z - .165f, z - .172f, c, .032f, .024f, BLACK2); tube(z + .131f, z + .133f, c, .019f, {.35f,.8f,.55f}, 18);
        for (float zz : {z + .06f, z - .07f}) ring(zz + .006f, zz - .006f, c, .0205f, .017f, BLACK2);
        tube(z + .012f, z - .012f, c + .024f, .010f, BLACK2, 12);
        rlPushMatrix(); rlTranslatef(.024f, 0, 0); tube(z + .009f, z - .009f, c, .009f, BLACK2, 12); rlPopMatrix();
    } else {               // arco-iris: moldura aberta que troca de cor
        const float t = (float)GetTime() * 2.5f;
        const Col rgb = {.55f + .45f * std::sin(t), .55f + .45f * std::sin(t + 2.1f), .55f + .45f * std::sin(t + 4.2f)};
        base(.032f, .018f, BLACK2);
        for (float x : {-.025f, .025f}) post(x, z + .006f, z - .012f, y + .01f, c + .016f, .0028f, rgb);
        post(0, z + .006f, z - .012f, c + .015f, c + .020f, .028f, rgb);
        glass(z - .004f, c, .022f, .017f, false);
    }
}
static void line(float x0, float y0, float x1, float y1);
// reticulo na tela ao mirar, um desenho e uma cor para cada mira nova
static void reticle(int a, float cx, float cy) {
    auto dot = [&](float x, float y, float s) { quad(x - s / 2, y - s / 2, s, s); };
    auto arc = [&](float rad, float from, float to, float s) { for (float g = from; g < to; g += 1.8f / rad) dot(cx + std::cos(g) * rad, cy + std::sin(g) * rad, s); };
    if (a == 6) { color(.15f, 1, .35f); disc(cx, cy, 3.5f, 3.5f); }
    else if (a == 7) { color(1, .68f, .05f); line(cx - 11, cy + 13, cx, cy); line(cx, cy, cx + 11, cy + 13); dot(cx, cy + 22, 3); dot(cx, cy + 30, 2); }
    else if (a == 8) { color(.1f, .95f, 1); arc(19, 0, 6.28f, 2); disc(cx, cy, 2.5f, 2.5f); dot(cx - 24, cy, 4); dot(cx + 24, cy, 4); dot(cx, cy + 24, 4); }
    else if (a == 9) { color(.78f, .3f, 1); line(cx - 18, cy, cx - 6, cy); line(cx + 6, cy, cx + 18, cy); line(cx, cy - 18, cx, cy - 6); line(cx, cy + 6, cx, cy + 18); dot(cx, cy, 3); }
    else if (a == 10) { color(1, .5f, .08f);
        for (float sx : {-1.f, 1.f}) for (float sy : {-1.f, 1.f}) { line(cx + sx * 24, cy + sy * 18, cx + sx * 12, cy + sy * 18); line(cx + sx * 24, cy + sy * 18, cx + sx * 24, cy + sy * 8); }
        color(1, 1, 1); line(cx - 6, cy, cx + 6, cy); line(cx, cy - 6, cx, cy + 6); }
    else { const float t = (float)GetTime() * 2.5f;
        color(.55f + .45f * std::sin(t), .55f + .45f * std::sin(t + 2.1f), .55f + .45f * std::sin(t + 4.2f));
        line(cx - 14, cy, cx + 14, cy); line(cx, cy, cx, cy + 14); disc(cx, cy, 3, 3); arc(17, 3.5f, 5.9f, 2.5f); }
    color(1, 1, 1);
}
static const Col AK_MAD = {.50f,.28f,.12f}, AK_MAD2 = {.36f,.19f,.08f};
static void newStock(int id, int camo) {   // coronha original das armas novas
    const Ref r = {228, 171};
    const Col tint = camoColor(camo);
    if (id == 23) {   // ak-47: coronha de madeira
        const Col w = camo ? tint : AK_MAD;
        poly(r, {{298,150},{404,160},{410,212},{398,216},{298,182}}, .020f, w, .010f);
        poly(r, {{404,159},{414,160},{419,214},{409,215}}, .022f, BLACK2, .004f);
    }
    if (id == 24) {   // scar-h: coronha rebativel com apoio de rosto
        const Col t = camo ? tint : TAN;
        poly(r, {{298,144},{330,142},{336,180},{298,178}}, .019f, t, .006f);
        poly(r, {{326,140},{396,142},{398,158},{326,160}}, .022f, t, .008f);
        poly(r, {{384,156},{406,156},{410,216},{386,214}}, .022f, t, .008f);
        bar(r, {330,176}, {390,206}, 9, .009f, t);
        poly(r, {{404,142},{414,144},{418,216},{408,216}}, .024f, BLACK2, .004f);
    }
    if (id == 13) { const Col b = camo ? tint : TANDARK, f = camo ? tint : TAN;
        bar(r, {296,152}, {356,150}, 13, .013f, b); bar(r, {296,182}, {352,204}, 12, .013f, b);      // coronha vazada
        poly(r, {{318,134},{384,132},{388,148},{316,148}}, .018f, f, .008f);                        // apoio do rosto
        poly(r, {{350,146},{390,144},{398,212},{358,212}}, .022f, b, .009f);
        poly(r, {{390,142},{404,144},{408,214},{396,214}}, .025f, BLACK2, .005f);
    }
    if (id == 15) { const Col f = camo ? tint : OLIVA;
        poly(r, {{316,148},{398,146},{402,190},{316,196}}, .025f, f, .012f);
        poly(r, {{352,188},{400,188},{404,224},{384,224}}, .022f, f, .009f);
        poly(r, {{396,144},{410,146},{412,226},{400,226}}, .028f, BLACK2, .005f);
    }
    if (id == 16) { const Col f = camo ? tint : BLACK2;
        poly(r, {{296,152},{394,158},{402,212},{296,188}}, .022f, f, .012f);
        poly(r, {{392,156},{406,159},{412,214},{400,214}}, .026f, BLACK2, .005f);
    }
    if (id == 17) { const Col b = camo ? tint : TAN;
        poly(r, {{290,148},{352,150},{348,168},{292,172}}, .022f, b, .009f);                          // coronha com furo
        poly(r, {{346,132},{400,136},{404,210},{360,206}}, .024f, b, .012f);
        poly(r, {{288,184},{362,194},{364,208},{290,204}}, .020f, b, .008f);
        poly(r, {{398,134},{410,136},{413,212},{402,212}}, .027f, BLACK2, .005f);
    }
    if (id == 18) { const Col f = camo ? tint : TANDARK;
        poly(r, {{294,144},{320,146},{320,188},{294,184}}, .022f, BLACK2, .006f);                     // dobradica
        poly(r, {{316,146},{392,142},{394,162},{318,166}}, .022f, f, .009f);
        poly(r, {{318,178},{394,196},{394,212},{318,190}}, .018f, f, .007f);
        poly(r, {{380,144},{404,142},{408,214},{386,214}}, .024f, f, .008f);
    }
    if (id == 21) { const Col b = camo ? tint : PRETO, f = camo ? tint : OLIVA;
        poly(r, {{302,148},{352,148},{352,192},{302,192}}, .022f, b, .008f);
        poly(r, {{330,132},{386,132},{388,150},{330,150}}, .022f, f, .009f);
        poly(r, {{348,148},{398,146},{400,214},{354,200}}, .028f, f, .011f);
        poly(r, {{396,140},{409,142},{412,220},{399,220}}, .033f, BLACK2, .006f);
        rod(r, 372, 384, 224, 5, ACO); bar(r, {378,204}, {378,228}, 5, .005f, BLUED);
    }
    if (id == 19) {
        for (float x : {-.018f, .018f}) { rlPushMatrix(); rlTranslatef(x, 0, 0);
            bar(r, {298,150}, {380,150}, 5, .0035f, BLUED); bar(r, {298,184}, {378,200}, 5, .0035f, BLUED); rlPopMatrix(); }
        bar(r, {378,144}, {380,206}, 10, .022f, BLACK2); screw(r, 302, 162, .027f, 5, ACO);
    }
}
// armas 22 a 26: VETOR 45, AK-47, SCAR-H, AA-12 e a minigun TORNADO
static void extraBody(int id, int camo, bool irons) {
    const Ref r = {228, 171};
    const Col tint = camoColor(camo);
    auto pri = [&](Col base) { return camo ? tint : base; };
    auto aux = [&](Col base) { return camo ? Col{tint.r * .72f, tint.g * .72f, tint.b * .72f, tint.pat} : base; };
    const float hf = FR[id].front, mz = muzzleZ(id), br = FR[id].barrelR;
    auto sights = [&](float front, float rear, float base, float top) {   // poste na frente, aro atras
        bar(r, {front, base}, {front, top}, 2.4f, .0016f, BLUED);
        poly(r, {{front - 5, base},{front + 5, base},{front + 3, base - 5},{front - 3, base - 5}}, .006f, BLACK2, .002f);
        poly(r, {{rear - 5, base},{rear + 5, base},{rear + 3, top + 8},{rear - 3, top + 8}}, .006f, BLACK2, .002f);
        aro(r, rear, top, 8.5f, 6, .004f, BLACK2);
    };
    if (id != 26) { tube(hf + .02f, mz, .018f, br, BLUED); ring(mz + .012f, mz - .002f, .018f, br * 1.35f, br * .55f, ACO); }
    if (id == 22) {   // VETOR 45: corpo anguloso com o bloco inclinado a frente do punho
        const Col b = pri({.60f,.52f,.36f}), f = aux(PRETO);
        poly(r, {{150,138},{292,138},{300,148},{300,172},{150,172}}, .022f, f, .006f);
        poly(r, {{146,170},{236,170},{228,200},{214,232},{196,236},{160,200},{146,190}}, .024f, b, .008f);
        side(r, {{166,178},{222,178},{206,222},{196,224}}, .0245f, .0012f, BLACK2);
        side(r, {{178,150},{246,150},{246,161},{178,161}}, .0222f, .001f, ACO);
        for (float u = 154; u < 176; u += 7) side(r, {{u,143},{u + 4,143},{u + 4,165},{u,165}}, .0222f, .001f, FURO);
        poly(r, {{236,170},{300,170},{294,194},{238,194}}, .020f, b, .006f);
        punho(r, aux(BLACK2), b);
        bar(r, {298,148}, {342,148}, 8, .008f, BLUED); poly(r, {{338,142},{348,142},{352,200},{342,200}}, .018f, f, .004f);   // coronha dobravel
        trilho(r, 154, 290, 138, CINZA);
        if (irons) sights(162, 280, 136, 121);
        for (UV q : {UV{158,160}, UV{262,182}, UV{286,155}}) screw(r, q.u, q.v, .0245f, 3.5f, ACO);
    } else if (id == 23) {   // AK-47: caixa de aco e madeira
        const Col w = pri(AK_MAD), w2 = aux(AK_MAD2), m = aux({.17f,.17f,.19f});
        tube(Z(r, 196), Z(r, 108), Y(r, 148), .0095f, m, 16);                                     // tubo de gas
        poly(r, {{138,142},{192,142},{192,156},{140,154}}, .017f, w, .007f);                       // telha superior
        poly(r, {{138,163},{196,163},{196,188},{150,184}}, .022f, w, .012f);                       // guarda-mao
        for (float u : {150.f, 164.f, 178.f}) side(r, {{u,170},{u + 8,170},{u + 8,176},{u,176}}, .0224f, .001f, w2);
        hoop(r, 140, 171, 13, 7, .004f, ACO); poly(r, {{102,144},{112,144},{114,172},{104,172}}, .010f, m, .003f);
        poly(r, {{194,156},{300,154},{300,182},{194,182}}, .021f, m, .006f);                       // caixa
        poly(r, {{198,143},{290,143},{300,155},{196,157}}, .018f, m, .012f);                       // tampa arredondada
        for (float u = 206; u < 284; u += 14) side(r, {{u,146},{u + 3,146},{u + 3,153},{u,153}}, .0184f, .0009f, CINZA);
        side(r, {{214,160},{256,160},{256,166},{214,166}}, .0215f, .001f, ACO);
        bar(r, {260,166}, {286,176}, 5, .003f, ACO);                                              // seletor
        punho(r, w2, m);
        for (UV q : {UV{204,172}, UV{222,174}, UV{282,166}, UV{294,176}}) screw(r, q.u, q.v, .0215f, 2.8f, ACO);
        if (irons) { poly(r, {{46,160},{60,160},{58,140},{50,140}}, .007f, m, .002f); sights(54, 196, 143, 121); }
    } else if (id == 24) {   // SCAR-H: trilho inteiro e corpo areia
        const Col b = pri(TAN), f = aux(TANDARK);
        poly(r, {{112,139},{300,139},{300,170},{120,170},{112,162}}, .024f, b, .006f);
        poly(r, {{118,170},{172,170},{168,186},{126,182}}, .022f, b, .008f);
        for (float u = 122; u < 166; u += 13) side(r, {{u,150},{u + 8,150},{u + 8,161},{u,161}}, .0243f, .001f, FURO);
        poly(r, {{170,168},{296,168},{298,190},{262,196},{210,196},{208,188},{172,186}}, .022f, f, .006f);
        side(r, {{206,148},{252,148},{252,160},{206,160}}, .0243f, .001f, ACO);
        bar(r, {188,150}, {204,150}, 6, .028f, BLACK2);                                           // alavanca
        punho(r, aux(BLACK2), f);
        trilho(r, 116, 296, 139, CINZA);
        for (UV q : {UV{184,178}, UV{266,180}, UV{290,154}, UV{128,166}}) screw(r, q.u, q.v, .0245f, 3.5f, ACO);
        if (irons) sights(128, 286, 138, 121);
    } else if (id == 25) {   // AA-12: caixa grossa com alca de transporte
        const Col b = pri({.24f,.25f,.28f}), f = aux(BLACK2);
        poly(r, {{112,139},{318,139},{330,154},{330,184},{112,180}}, .032f, b, .016f);
        poly(r, {{326,148},{368,156},{374,206},{360,208},{326,184}}, .030f, f, .012f);             // coronha fixa
        poly(r, {{366,155},{376,157},{382,208},{372,209}}, .032f, BLACK2, .004f);
        poly(r, {{118,178},{162,178},{158,196},{124,192}}, .028f, f, .010f);
        hoop(r, 108, 171, 15, 9, .006f, ACO);
        for (float u = 124; u < 196; u += 14) side(r, {{u,148},{u + 7,148},{u + 7,170},{u,170}}, .0323f, .001f, FURO);
        side(r, {{214,150},{268,150},{268,164},{214,164}}, .0323f, .001f, ACO);
        punho(r, f, f);
        bar(r, {164,139}, {176,121}, 7, .006f, f); bar(r, {176,121}, {270,121}, 7, .006f, f); bar(r, {270,121}, {284,139}, 7, .006f, f);
        for (UV q : {UV{130,160}, UV{204,174}, UV{300,160}, UV{318,176}}) screw(r, q.u, q.v, .0322f, 4, ACO);
        if (irons) sights(186, 262, 120, 106);
    } else if (id == 26) {   // TORNADO: seis canos, motor e caixa de municao
        const Col b = pri({.30f,.32f,.36f}), f = aux(BLACK2);
        for (int i = 0; i < 6; i++) { const float a = i * 1.0472f + .5236f; rlPushMatrix(); rlTranslatef(std::cos(a) * .024f, std::sin(a) * .024f - .006f, 0);
            tube(hf, mz, .0f, br, i % 2 ? STEEL : BLUED, 14); ring(mz + .014f, mz - .002f, 0, br * 1.25f, br * .6f, ACO); rlPopMatrix(); }
        rlPushMatrix(); rlTranslatef(0, -.006f, 0);
        tube(hf, mz + .04f, 0, .009f, f, 12);
        for (float z : {hf - .02f, hf - .12f, mz + .05f}) tube(z, z - .016f, 0, .037f, ACO, 24);
        tube(hf + .09f, hf, 0, .046f, b, 24); tube(hf + .16f, hf + .09f, 0, .038f, f, 24);
        rlPopMatrix();
        poly(r, {{228,146},{300,146},{300,196},{228,196}}, .032f, b, .012f);                       // motor
        for (float u = 238; u < 292; u += 10) side(r, {{u,156},{u + 4,156},{u + 4,186},{u,186}}, .0325f, .001f, FURO);
        side(r, {{232,190},{296,190},{296,194},{232,194}}, .0325f, .001f, {.9f,.7f,.1f});
        punho(r, f, f);
        bar(r, {150,148}, {168,122}, 7, .006f, f); bar(r, {168,122}, {262,122}, 9, .009f, f); bar(r, {262,122}, {276,146}, 7, .006f, f);
        if (irons) sights(176, 256, 121, 106);
    }
}
static void newBody(int id, int camo) {
    const Ref r = {228, 171};
    const Col tint = camoColor(camo);
    auto pri = [&](Col base) { return camo ? tint : base; };
    auto aux = [&](Col base) { return camo ? Col{tint.r * .76f, tint.g * .76f, tint.b * .76f, tint.pat} : base; };
    const float hf = FR[id].front, mz = muzzleZ(id), br = FR[id].barrelR;
    if (id != 20) {   // cano comum a todas
        tube(hf + .02f, mz, .018f, br, camo ? aux(BLUED) : BLUED);
        ring(mz + .012f, mz - .002f, .018f, br * 1.3f, br * .55f, ACO);
    }
    if (id == 12) {   // LINCE BP: bullpup, pente atras do punho
        const Col b = pri(OLIVA), f = aux(BLACK2);
        poly(r, {{100,148},{196,143},{196,195},{112,188}}, .025f, f, .012f);                       // guarda-mao
        for (float u = 114; u < 180; u += 15) side(r, {{u,156},{u + 8,156},{u + 3,179},{u - 5,179}}, .0252f, .0012f, FURO);
        poly(r, {{192,143},{300,140},{300,194},{192,197}}, .027f, b, .012f);                       // caixa
        poly(r, {{298,140},{392,143},{398,208},{300,194}}, .028f, b, .014f);                       // corpo/coronha
        poly(r, {{390,143},{408,146},{410,210},{394,210}}, .030f, BLACK2, .006f);                  // soleira
        poly(r, {{300,192},{345,196},{345,207},{302,205}}, .018f, f, .004f);                       // boca do pente
        side(r, {{318,152},{362,153},{362,165},{318,164}}, .0285f, .001f, ACO);                    // ejecao
        side(r, {{196,171},{385,173},{385,176},{196,174}}, .0288f, .001f, CINZA);
        trilho(r, 126, 320, 140, CINZA); massa(r, 140, 148);
        poly(r, {{277,141},{282,126},{296,126},{300,141}}, .012f, BLACK2, .003f);
        for (UV q : {UV{205,183}, UV{292,152}, UV{372,190}, UV{152,149}}) screw(r, q.u, q.v, .027f, 3.5f, ACO);
        punho(r, f, b);
    } else if (id == 13) {   // AGUIA DMR
        const Col b = pri(TANDARK), f = aux(TAN);
        poly(r, {{70,154},{84,147},{168,145},{168,190},{82,188}}, .023f, f, .012f);
        for (int k = 0; k < 6; k++) { float u = 82 + k * 14.f; side(r, {{u,158},{u + 9,158},{u + 9,165},{u,165}}, .0232f, .001f, FURO); side(r, {{u,173},{u + 9,173},{u + 9,180},{u,180}}, .0232f, .001f, FURO); }
        poly(r, {{166,143},{298,141},{298,174},{166,177}}, .026f, b, .010f);
        poly(r, {{170,174},{290,173},{278,196},{182,196}}, .022f, f, .007f);
        side(r, {{196,150},{250,149},{250,160},{196,161}}, .0272f, .001f, ACO);
        trilho(r, 90, 296, 138, CINZA);
        screw(r, 370, 160, .023f, 7, ACO); screw(r, 298, 162, .026f, 4, ACO); screw(r, 160, 168, .025f, 4, ACO);
        punho(r, aux(BLACK2), b);
    } else if (id == 14) {   // ENXAME P50: compacta, pente deitado em cima
        const Col b = pri(PRETO), f = aux(BLACK2);
        poly(r, {{132,145},{320,143},{322,190},{132,184}}, .028f, b, .014f);
        poly(r, {{318,143},{364,150},{368,230},{320,212}}, .030f, b, .016f);
        poly(r, {{362,149},{378,154},{380,232},{366,232}}, .030f, BLACK2, .007f);
        poly(r, {{134,182},{160,182},{168,232},{146,230}}, .022f, f, .009f);                        // alca da frente
        poly(r, {{146,226},{205,214},{210,229},{150,238}}, .022f, f, .008f);
        poly(r, {{200,186},{218,186},{214,222},{200,220}}, .018f, f, .007f);
        poly(r, {{268,188},{322,188},{322,212},{290,240}}, .024f, b, .010f);
        poly(r, {{276,232},{322,208},{324,228},{282,246}}, .022f, b, .008f);
        punho(r, f, f);
        side(r, {{150,168},{316,168},{316,172},{150,172}}, .029f, .001f, CINZA);
        for (UV q : {UV{146,160}, UV{308,160}, UV{340,196}, UV{190,178}}) screw(r, q.u, q.v, .029f, 4, ACO);
        for (float u : {136.f, 312.f}) poly(r, {{u,127},{u + 9,127},{u + 11,145},{u - 2,145}}, .016f, BLACK2, .003f);
        massa(r, 146, 134); poly(r, {{282,129},{285,122},{295,122},{298,129}}, .012f, BLACK2, .002f);
    } else if (id == 15) {   // COLOSSO MG
        const Col b = pri(PRETO), f = aux(OLIVA);
        tube(Z(r, 165), Z(r, 66), .018f, .022f, f, 20);                                             // camisa perfurada
        for (float u = 76; u < 158; u += 13) { screw(r, u, 164, .0215f, 3.6f, FURO); screw(r, u + 6, 178, .0215f, 3.6f, FURO); }
        hoop(r, 68, 171, 17, 10, .005f, BLACK2); hoop(r, 160, 171, 17, 10, .005f, BLACK2);
        poly(r, {{160,142},{318,142},{318,196},{160,196}}, .033f, b, .010f);
        poly(r, {{178,132},{296,132},{308,143},{172,143}}, .028f, f, .008f);                         // tampa da fita
        side(r, {{200,153},{272,153},{272,168},{200,168}}, .034f, .001f, ACO);
        for (float u = 176; u <= 304; u += 21) { screw(r, u, 186, .033f, 3.5f, ACO); }
        trilho(r, 182, 290, 130, CINZA);
        bar(r, {112,150}, {128,126}, 6, .004f, BLUED); bar(r, {128,126}, {170,126}, 9, .009f, BLACK2); bar(r, {170,126}, {182,142}, 6, .004f, BLUED);
        massa(r, 84, 152);
        bipe(r, 92, 196, 62);
        punho(r, aux(BLACK2), b);
    } else if (id == 16) {   // CICLONE 12: escopeta semiautomatica
        const Col b = pri(BLUED), f = aux(BLACK2);
        rod(r, 62, 170, 187, 7.5f, camo ? aux(BLUED) : BLACK2); hoop(r, 64, 187, 10, 4, .005f, ACO);   // tubo de cartuchos
        poly(r, {{100,176},{176,176},{176,199},{106,197}}, .024f, f, .012f);
        for (float u = 112; u < 168; u += 11) side(r, {{u,178},{u + 4,178},{u + 1,196},{u - 3,196}}, .0245f, .001f, CINZA);
        for (float u = 76; u < 166; u += 12) poly(r, {{u,158},{u + 4,158},{u + 4,166},{u,166}}, .004f, b, .001f);
        poly(r, {{68,155},{170,155},{170,159},{68,159}}, .007f, BLACK2, .001f);                       // nervura
        poly(r, {{168,145},{296,145},{300,193},{168,195}}, .027f, b, .011f);
        side(r, {{196,154},{246,154},{246,170},{196,170}}, .0278f, .001f, ACO);
        for (int i = 0; i < 5; i++) { float u = 182 + i * 20.f;                                      // cartuchos na lateral
            for (float s : {-1.f, 1.f}) { rlPushMatrix(); rlTranslatef(s * .031f, 0, 0);
                poly(r, {{u,172},{u + 11,172},{u + 11,192},{u,192}}, .005f, VERMELHO, .003f);
                poly(r, {{u,192},{u + 11,192},{u + 11,197},{u,197}}, .0055f, LATAO, .002f); rlPopMatrix(); } }
        trilho(r, 176, 290, 141, CINZA); massa(r, 80, 158);
        poly(r, {{277,143},{282,127},{294,127},{298,143}}, .012f, BLACK2, .003f);
        punho(r, f, b);
    } else if (id == 17) {   // GAVIAO SR
        const Col b = pri(TAN), f = aux(OLIVA);
        for (float x : {-1.f, 1.f}) { rlPushMatrix(); rlTranslatef(x * br * .9f, 0, 0); rod(r, 6, 86, 171, 1.5f, ACO); rlPopMatrix(); }   // cano estriado
        poly(r, {{90,160},{170,152},{170,188},{96,180}}, .022f, b, .012f);
        poly(r, {{166,143},{296,143},{296,180},{166,188}}, .025f, f, .010f);
        poly(r, {{168,143},{292,139},{292,145},{168,148}}, .010f, BLACK2, .002f);
        bar(r, {262,156}, {282,178}, 5, .004f, ACO); disco(r, 283, 180, 6, .008f, BLACK2);
        side(r, {{356,150},{394,152},{394,157},{356,155}}, .025f, .001f, BLACK2);
        bipe(r, 108, 186, 58);
        for (UV q : {UV{120,170}, UV{178,176}, UV{286,160}, UV{384,188}}) screw(r, q.u, q.v, .026f, 4, ACO);
        punho(r, aux(BLACK2), f);
    } else if (id == 18) {   // BISAO BR: fuzil de batalha
        const Col b = pri(TAN), f = aux(TANDARK);
        poly(r, {{88,142},{296,140},{298,168},{88,166}}, .027f, b, .009f);                            // parte de cima inteirica
        poly(r, {{94,165},{170,165},{170,188},{106,186}}, .025f, b, .010f);
        poly(r, {{168,166},{296,167},{282,198},{178,196}}, .025f, f, .009f);
        for (float u = 100; u < 164; u += 16) side(r, {{u,150},{u + 9,150},{u + 9,158},{u,158}}, .0272f, .001f, FURO);
        side(r, {{190,149},{248,149},{248,161},{190,161}}, .0276f, .001f, BLACK2);
        side(r, {{198,152},{240,152},{240,157},{198,157}}, .0284f, .0008f, ACO);
        rod(r, 120, 138, 146, 3.5f, BLACK2); side(r, {{126,142},{134,142},{134,150},{126,150}}, .032f, .004f, BLACK2);
        trilho(r, 94, 292, 138, CINZA); massa(r, 102, 145);
        poly(r, {{277,141},{282,126},{294,126},{298,141}}, .012f, BLACK2, .003f);
        for (UV q : {UV{178,178}, UV{282,172}, UV{120,176}, UV{306,166}}) screw(r, q.u, q.v, .028f, 3.8f, ACO);
        punho(r, aux(BLACK2), f);
    } else if (id == 19) {   // PICADA 9: submetralhadora curta, pente no punho
        const Col b = pri(PRETO), f = aux(BLACK2);
        poly(r, {{170,143},{300,143},{300,190},{170,188}}, .026f, b, .007f);
        for (float u = 180; u < 292; u += 7) side(r, {{u,147},{u + 2,147},{u + 2,156},{u,156}}, .0262f, .0007f, FURO);
        side(r, {{176,170},{296,170},{296,174},{176,174}}, .027f, .001f, CINZA);
        hoop(r, 166, 171, 14, 7, .008f, ACO);
        disco(r, 232, 139, 7, .012f, BLACK2);                                                        // manopla no topo
        massa(r, 180, 143); poly(r, {{277,143},{282,126},{294,126},{298,143}}, .013f, BLACK2, .003f);
        poly(r, {{170,186},{210,188},{206,200},{176,198}}, .021f, f, .006f);
        punho(r, f, b);
        for (UV q : {UV{186,180}, UV{288,180}, UV{258,183}}) screw(r, q.u, q.v, .027f, 3.5f, ACO);
    } else if (id == 20) {   // MARRETA .50: revolver
        const Col b = pri(ACO), f = aux(MADEIRA);
        poly(r, {{112,156},{196,154},{196,172},{112,170}}, .012f, b, .006f);                          // cano
        rod(r, 110, 196, 168, 7, b); ring(Z(r, 114), Z(r, 108), Y(r, 168), 6 * PX, 3.2f * PX, BLACK2);
        rod(r, 122, 196, 183, 6, camo ? aux(ACO) : BLUED);
        for (float u = 122; u < 188; u += 12) side(r, {{u,157},{u + 7,157},{u + 7,161},{u,161}}, .0122f, .0009f, FURO);
        poly(r, {{112,150},{196,149},{196,155},{112,155}}, .006f, BLACK2, .001f);
        poly(r, {{116,150},{120,135},{126,135},{132,150}}, .004f, VERMELHO, .001f);                   // massa de mira
        poly(r, {{194,148},{262,146},{264,156},{194,157}}, .014f, b, .004f);                          // ponte superior
        poly(r, {{244,152},{262,146},{274,192},{244,194}}, .016f, b, .006f);
        poly(r, {{194,187},{248,187},{250,196},{196,195}}, .013f, b, .004f);
        poly(r, {{254,146},{260,135},{266,135},{266,147}}, .010f, BLACK2, .002f);
        poly(r, {{263,154},{282,141},{286,149},{270,166}}, .005f, BLACK2, .002f);                     // cao
        bar(r, {214,196}, {218,216}, 4.5f, .004f, b); bar(r, {218,216}, {246,217}, 4.5f, .004f, b); bar(r, {246,217}, {254,198}, 4.5f, .004f, b);
        bar(r, {234,195}, {230,207}, 4, .003f, BLACK2); bar(r, {230,207}, {235,213}, 3.5f, .003f, BLACK2);
        poly(r, {{248,184},{272,180},{288,222},{260,228}}, .018f, f, .010f);
        poly(r, {{261,224},{289,218},{304,258},{272,266}}, .020f, f, .012f);
        screw(r, 270, 208, .020f, 4, LATAO); screw(r, 256, 176, .017f, 4, BLACK2);
    } else if (id == 21) {   // TITA .50: antimaterial
        const Col b = pri(PRETO), f = aux(OLIVA);
        tube(Z(r, 78), mz + .07f, .018f, br * 1.35f, camo ? aux(BLUED) : BLUED, 18);
        for (int i = 0; i < 6; i++) { float x = i * 1.0472f; rlPushMatrix(); rlTranslatef(std::cos(x) * br * 1.3f, std::sin(x) * br * 1.3f, 0);
            tube(Z(r, 70), mz + .09f, .018f, .0028f, ACO, 8); rlPopMatrix(); }
        for (float z = mz + .006f; z < mz + .06f; z += .022f) {                                      // freio de boca gigante
            shape({{z + .016f,.040f},{z,.040f},{z,-.004f},{z + .016f,-.004f}}, .027f, camo ? aux(BLACK2) : BLACK2, .004f);
            sidePlate({{z + .012f,.030f},{z + .004f,.030f},{z + .004f,.006f},{z + .012f,.006f}}, .0272f, .0008f, FURO); }
        poly(r, {{78,152},{172,146},{172,196},{86,190}}, .029f, f, .013f);
        for (float u = 94; u < 160; u += 18) side(r, {{u,162},{u + 11,162},{u + 8,178},{u - 3,178}}, .0295f, .001f, FURO);
        poly(r, {{170,140},{304,140},{304,197},{170,199}}, .032f, b, .010f);
        side(r, {{194,150},{258,150},{258,164},{194,164}}, .033f, .001f, ACO);
        bar(r, {266,156}, {290,184}, 7, .005f, ACO); disco(r, 292, 187, 8, .012f, BLACK2);
        trilho(r, 92, 298, 137, CINZA);
        bipe(r, 100, 192, 72);
        for (UV q : {UV{182,188}, UV{292,150}, UV{120,154}, UV{372,166}}) screw(r, q.u, q.v, .033f, 4.5f, ACO);
        punho(r, aux(BLACK2), b);
    }
}
static void newMag(int id, int type) {
    const Ref r = {228, 171};
    if (id >= 22) {   // pentes das armas 22 a 26
        const Col gold = {.62f,.44f,.16f};
        const float k = type == 1 ? 1.35f : 1.f;
        if (id == 26) {   // caixa de municao com fita
            const float d = type == 1 || type == 2 ? 1.25f : 1.f;
            poly(r, {{214,212},{286,212},{286,212 + 48 * d},{214,212 + 48 * d}}, .034f * d, type == 3 ? gold : Col{.25f,.29f,.16f}, .008f);
            side(r, {{220,222},{280,222},{280,226},{220,226}}, .0345f * d, .001f, BLACK2);
            for (int i = 0; i < 6; i++) disco(r, 218.f + i * 1.5f, 208.f - i * 9, 3.6f, .014f, LATAO);
        } else if (id == 25 || type == 2) {   // tambor
            const float u = id == 22 ? 182.f : 186.f, v = id == 22 ? 252.f : 236.f, rad = (id == 25 ? 40.f : 31.f) * (type == 1 ? 1.2f : 1.f);
            poly(r, {{u - 9,180},{u + 9,180},{u + 9,v - rad + 8},{u - 9,v - rad + 8}}, .016f, PRETO, .003f);
            disco(r, u, v, rad, .030f, type == 3 ? gold : PRETO); disco(r, u, v, rad * .45f, .033f, ACO); disco(r, u, v, rad * .14f, .035f, BLACK2);
        } else if (id == 22) {   // pente reto e comprido
            poly(r, {{172,215},{192,215},{189,215 + 62 * k},{169,215 + 62 * k}}, .013f, type == 3 ? gold : PRETO, .004f);
            poly(r, {{167,215 + 62 * k},{191,215 + 62 * k},{191,221 + 62 * k},{167,221 + 62 * k}}, .016f, BLACK2, .002f);
        } else if (id == 23) {   // banana
            const Col c = type == 3 ? gold : Col{.42f,.17f,.07f};
            poly(r, {{180,178},{208,178},{201,212},{172,208}}, .014f, c, .004f);
            poly(r, {{172,208},{201,212},{186,212 + 32 * k},{160,200 + 32 * k}}, .014f, c, .004f);
            poly(r, {{160,200 + 32 * k},{186,212 + 32 * k},{170,228 + 34 * k},{148,212 + 34 * k}}, .014f, c, .004f);
            for (float v : {194.f, 222.f}) side(r, {{176,v},{200,v + 4},{199,v + 7},{175,v + 3}}, .0145f, .0008f, BLACK2);
        } else {   // scar: pente largo de 7.62
            const Col c = type == 3 ? gold : TANDARK;
            poly(r, {{174,184},{208,184},{204,184 + 56 * k},{170,184 + 56 * k}}, .016f, c, .004f);
            for (float u : {180.f, 190.f, 198.f}) side(r, {{u,194},{u + 3,194},{u,180 + 54 * k},{u - 3,180 + 54 * k}}, .0165f, .0008f, BLACK2);
            poly(r, {{168,184 + 56 * k},{206,184 + 56 * k},{206,191 + 56 * k},{168,191 + 56 * k}}, .018f, BLACK2, .002f);
        }
        return;
    }
    const float k = type == 1 ? 1.35f : 1.f;
    const Col gold = {.62f,.44f,.16f};
    const Col c = type == 3 ? gold : PRETO;
    if (id == 20) {   // tambor do revolver
        const float rad = type == 1 || type == 2 ? 23.f : 20.f, hw = type == 2 ? .030f : .025f;
        disco(r, 220, 171, 4, hw + .002f, ACO);
        poly(r, {{196,171 - rad + 6},{202,171 - rad},{238,171 - rad},{244,171 - rad + 6},{244,171 + rad - 6},{238,171 + rad},{202,171 + rad},{196,171 + rad - 6}}, hw, type == 3 ? gold : BLUED, .010f);
        for (float v : {-.55f, .1f, .7f}) side(r, {{204,171 + v * rad - 2},{236,171 + v * rad - 2},{236,171 + v * rad + 3},{204,171 + v * rad + 3}}, hw, .0012f, FURO);
    } else if (id == 14) {   // pente horizontal translucido
        const float u1 = type == 1 || type == 2 ? 334.f : 310.f, h = type == 2 ? 120.f : 128.f;
        poly(r, {{146,h},{u1,h},{u1,143},{146,143}}, .017f, type == 3 ? gold : Col{.30f,.27f,.20f}, .005f);
        for (float u = 156; u < u1 - 10; u += 9) side(r, {{u,h + 4},{u + 5,h + 4},{u + 5,139},{u,139}}, .017f, .0009f, LATAO);
    } else if (id == 16) {   // tubo de cartuchos estendido
        if (type == 1) { rod(r, 36, 64, 187, 7.5f, BLUED); hoop(r, 38, 187, 10, 4, .005f, ACO); }
        if (type == 2) { disco(r, 190, 222, 30, .030f, PRETO); disco(r, 190, 222, 10, .033f, ACO); }
        if (type == 3) hoop(r, 120, 187, 11, 7, .010f, gold);
    } else if (id == 15 || type == 2) {   // tambor
        const float u = id == 12 ? 322.f : id == 19 ? 265.f : 190.f, v = id == 19 ? 282.f : 232.f;
        const float rad = (id == 15 ? 38.f : 33.f) * (type == 1 ? 1.2f : 1.f);
        poly(r, {{u - 14,192},{u + 14,192},{u + 14,v - 14},{u - 14,v - 14}}, .016f, c, .004f);
        disco(r, u, v, rad, .034f, type == 3 ? gold : id == 15 ? OLIVA : PRETO);
        disco(r, u, v, rad * .68f, .036f, BLACK2); disco(r, u, v, rad * .22f, .040f, ACO);
        for (int i = 0; i < 6; i++) screw(r, u + std::cos(i * 1.047f) * rad * .47f, v + std::sin(i * 1.047f) * rad * .47f, .036f, 3.2f, ACO);
    } else if (id == 19) {   // fino, dentro do punho
        const float e = 262 + 40 * k;
        poly(r, {{258,252},{281,248},{281 + (e - 252) * .4f,e},{258 + (e - 252) * .4f,e + 4}}, .013f, c, .004f);
        poly(r, {{256 + (e - 252) * .4f,e},{283 + (e - 252) * .4f,e - 4},{285 + (e - 252) * .4f,e + 5},{258 + (e - 252) * .4f,e + 9}}, .016f, BLACK2, .003f);
    } else {
        float u0 = 180, w = 36, top = 193, len = 62, bend = 6;
        if (id == 12) { u0 = 306; w = 34; top = 200; len = 82; bend = -10; }
        if (id == 13) { len = 52; bend = 4; }
        if (id == 17) { u0 = 186; w = 30; len = 36; bend = 0; }
        if (id == 18) { u0 = 182; w = 36; len = 58; bend = 10; }
        if (id == 21) { u0 = 178; w = 48; top = 197; len = 66; bend = 0; }
        len *= k;
        const float m = top + len * .5f, e = top + len;
        poly(r, {{u0,top},{u0 + w,top},{u0 + w - bend * .35f,m},{u0 - bend * .35f,m}}, id == 21 ? .022f : .015f, c, .005f);
        poly(r, {{u0 - bend * .35f,m},{u0 + w - bend * .35f,m},{u0 + w - bend,e},{u0 - bend,e}}, id == 21 ? .022f : .015f, c, .005f);
        poly(r, {{u0 - bend - 2,e - 1},{u0 + w - bend + 2,e - 1},{u0 + w - bend + 2,e + 7},{u0 - bend - 2,e + 7}}, id == 21 ? .025f : .018f, BLACK2, .003f);
        for (float x : {.3f, .7f}) bar(r, {u0 + w * x,top + 4}, {u0 + w * x - bend,e - 4}, 3, id == 21 ? .0228f : .0158f, BLACK2);
    }
}
// faiscas em volta da arma com a camuflagem de nivel 100
static void sparkles(float z0, float z1, int theme) {
    const float t = (float)GetTime();
    rlDrawRenderBatchActive(); rlDisableDepthMask();
    rlBegin(RL_QUADS);
    for (int i = 0; i < 22; i++) {
        const float cycle = t * (.35f + (i % 5) * .06f) + i * .618f, life = cycle - std::floor(cycle);
        const float seed = std::fmod(i * 7.31f + std::floor(cycle) * 3.77f, 1.f);
        const float z = z0 + (z1 - z0) * std::fmod(i * .381f + seed, 1.f), y = -.05f + std::fmod(i * .217f + seed, 1.f) * .12f + life * .035f;
        const float x = (i % 2 ? .042f : -.042f), s = .0085f * std::sin(life * 3.14159f);
        const Col c = theme == 1 ? (i % 3 == 0 ? Col{1.f,.55f,.45f} : i % 3 == 1 ? Col{1.f,.08f,.08f} : Col{.6f,0.f,.03f})
                    : theme == 2 ? (i % 3 == 0 ? Col{1.f,1.f,1.f} : i % 3 == 1 ? Col{.72f,.55f,1.f} : Col{.45f,.8f,1.f})
                    : i % 3 == 0 ? Col{.4f,.95f,1.f} : i % 3 == 1 ? Col{1.f,.82f,.3f} : Col{1.f,.45f,.9f};
        rlColor4f(c.r, c.g, c.b, .9f);
        rlVertex3f(x, y + s, z); rlVertex3f(x, y, z + s * .22f); rlVertex3f(x, y - s, z); rlVertex3f(x, y, z - s * .22f);
        rlVertex3f(x, y, z + s); rlVertex3f(x, y - s * .22f, z); rlVertex3f(x, y, z - s); rlVertex3f(x, y + s * .22f, z);
    }
    rlEnd();
    rlDrawRenderBatchActive(); rlEnableDepthMask();
}
static void camoScroll(int camo, float& u, float& v) {
    const float t = (float)GetTime();
    u = std::fmod(t * .075f, 1.f); v = std::fmod(t * -.11f, 1.f);
    if (camo == CAMO_ASCENSAO || camo == CAMO_RUBY) { u = std::fmod(t * .09f, 1.f); v = std::fmod(t * -.035f, 1.f); }
    if (camo == CAMO_MYTHIC) { u = std::fmod(t * .018f, 1.f); v = 0; }
}
static void buildGun(int id, const int* att, int camo, int only = -1) {
    const Frame& f = FR[id];
    const Col body = camoColor(camo), furn = {body.r * .7f, body.g * .7f, body.b * .7f, body.pat};
    goldParts = false;
    if (body.pat) {
        camoTex = camoTexture(camo);
        if (bakingGeo) camoU = camoV = 0; else camoScroll(camo, camoU, camoV);
    }
    goldParts = camo == CAMO_ASCENSAO;   // pecas douradas no nivel 100
    themeParts = camo == CAMO_RUBY ? 1 : camo == CAMO_MYTHIC ? 2 : 0;
    const float b = f.back, fr = f.front, hf = handFront(id), mz = muzzleZ(id), by = .018f;
    auto want = [&](int slot) { return (only < 0 || only == slot) && !(skipSight && slot == SL_SIGHT && only < 0); };
    if (only < 0) {
        if (id == PISTOL) {
            shape({{.03f,.045f},{-.148f,.045f},{-.158f,.032f},{-.158f,.008f},{.038f,.008f},{.042f,.028f}}, .017f, body);   // ferrolho
            shape({{.03f,.008f},{-.14f,.008f},{-.132f,-.014f},{.02f,-.014f}}, .015f, METAL);
            shape({{.0f,-.01f},{.045f,-.01f},{.082f,-.12f},{.037f,-.128f}}, .016f, POLY, .007f);   // cabo
            shape({{-.055f,-.014f},{-.045f,-.014f},{-.04f,-.047f},{-.052f,-.047f}}, .004f, DARK, .001f);
            shape({{-.052f,-.04f},{.012f,-.04f},{.015f,-.05f},{-.048f,-.05f}}, .004f, DARK, .001f);
            for (int i = 0; i < 5; i++) shape({{.028f - i*.009f,.04f},{.023f - i*.009f,.04f},{.019f - i*.009f,.012f},{.024f - i*.009f,.012f}}, .0182f, DARK, .001f);
        } else if (id >= 22) { extraBody(id, camo, att[SL_SIGHT] == 0); if (hasSlot(id, SL_STOCK) && att[SL_STOCK] == 0 && !fpGun) newStock(id, camo); }
        else if (id >= 12) { newBody(id, camo); if (id != 19 && hasSlot(id, SL_STOCK) && att[SL_STOCK] == 0) newStock(id, camo); }
        else if (id == 8) umpBody(camo);
        else if (id == 9) m4Body(camo, att[SL_SIGHT] != 0);
        else if (id == 11) ramBody(camo);
        else if (id >= 6) classicBody(id, camo);
        else {
            shape({{b,.04f},{fr,.04f},{fr,.0f},{b,.0f}}, .024f, body);                       // caixa superior
            shape({{b,.004f},{fr + .02f,.004f},{fr + .05f,-.034f},{b - .005f,-.034f}}, .021f, METAL);   // caixa inferior
            shape({{b - .06f,.03f},{b - .13f,.03f},{b - .13f,.012f},{b - .06f,.012f}}, .0255f, DARK, .002f);   // janela de ejecao
            for (int i = 0; i < 3; i++) tube(b - .03f - i * .07f, b - .04f - i * .07f, -.012f, .004f, STEEL, 8);
            shape({{-.012f,-.03f},{.028f,-.03f},{.07f,-.135f},{.028f,-.145f}}, .017f, POLY, .007f);     // empunhadura
            shape({{-.07f,-.062f},{-.01f,-.062f},{-.008f,-.07f},{-.066f,-.07f}}, .005f, DARK, .001f);   // guarda-mato
            shape({{-.07f,-.034f},{-.062f,-.034f},{-.062f,-.066f},{-.07f,-.066f}}, .005f, DARK, .001f);
            shape({{-.03f,-.034f},{-.022f,-.034f},{-.028f,-.056f},{-.036f,-.054f}}, .004f, STEEL, .001f);
            float hz = hf;
            if (id == 2) { tube(fr, hf - .16f, -.012f, .015f, DARK); shape({{fr - .03f,.006f},{hf,.006f},{hf,-.04f},{fr - .03f,-.04f}}, .026f, furn, .012f); }
            else { shape({{fr,.038f},{hz,.034f},{hz,-.014f},{fr,-.024f}}, .023f, furn, .011f);              // guarda-mao
                   for (int i = 0; i < 4; i++) { float z = fr - .02f - i * (fr - hz - .04f) / 4; shape({{z,.018f},{z - .018f,.018f},{z - .018f,.004f},{z,.004f}}, .0242f, DARK, .001f); } }
            for (float z = b - .01f; z > (id == 2 ? fr : hz + .02f); z -= .018f) shape({{z,.049f},{z - .01f,.049f},{z - .01f,.04f},{z,.04f}}, .011f, DARK, .001f);   // trilho
            if (id == 4) { shape({{fr + .06f,.05f},{fr - .06f,.05f},{fr - .05f,.066f},{fr + .05f,.066f}}, .004f, STEEL, .001f); }
            if (id == 3) { tube(-.045f, -.065f, .02f, .006f, STEEL); shape({{-.05f,.018f},{-.06f,.018f},{-.06f,-.01f},{-.05f,-.01f}}, .04f, STEEL, .002f); }
        }
        if (id < 6) tube(hf, mz, by, f.barrelR, DARK);                                   // cano
        if (id != PISTOL && id < 6) tube(hf - .04f, hf - .065f, by, f.barrelR * 1.6f, METAL);
        if (id < 6) { fineDetails(id); if (gunHi) realParts(id, body); }
    }
    if (want(SL_MUZZLE)) {
        int a = att[SL_MUZZLE]; float r = f.barrelR;
        if (a == 0 && (id < 6 || only == SL_MUZZLE)) tube(mz, mz - .022f, by, r * 1.35f, STEEL);
        if (a == 1) { tube(mz, mz - .13f, by, r * 2.1f, DARK, 18); tube(mz - .002f, mz - .014f, by, r * 2.25f, METAL, 18); tube(mz - .115f, mz - .132f, by, r * 2.25f, METAL, 18); }
        if (a == 2) { tube(mz, mz - .065f, by, r * 1.7f, METAL); for (int i = 0; i < 3; i++) shape({{mz - .01f - i*.018f, by + r*1.8f},{mz - .02f - i*.018f, by + r*1.8f},{mz - .02f - i*.018f, by + r*.6f},{mz - .01f - i*.018f, by + r*.6f}}, r, DARK, .001f); }
        if (a >= 4) newMuzzle(a, mz, by, r);
        if (a == 3) { tube(mz, mz - .015f, by, r * 1.3f, METAL); shape({{mz - .012f,by + r*2.4f},{mz - .055f,by + r*1.5f},{mz - .055f,by - r*1.5f},{mz - .012f,by - r*2.4f}}, r * 1.4f, STEEL, .003f); tube(mz - .03f, mz - .042f, by, r * 2.3f, DARK); }
    }
    if (want(SL_SIGHT)) {
        int a = att[SL_SIGHT]; float z = (b + fr) / 2, y = topY(id);
        if (a == 0 && builtinScope(id)) a = 3;
        if (a == 0 && id >= 6) {}   // miras de ferro ja fazem parte do modelo
        else if (a == 0 && id == 1) {   // VESPA: miras de aro, como na MP5
            const float zf = hf + .025f, zr = b - .035f, hy = .079f;
            shape({{zf + .014f,.024f},{zf - .014f,.024f},{zf - .012f,.056f},{zf + .012f,.056f}}, .008f, METAL, .003f);   // bloco da massa
            ring(zf - .007f, zf + .007f, hy, .024f, .0192f, METAL);                                                     // capuz redondo
            shape({{zf + .002f,.052f},{zf - .002f,.052f},{zf - .002f,hy},{zf + .002f,hy}}, .0016f, BLUED, .001f);        // pino
            shape({{zr + .02f,y - .002f},{zr - .02f,y - .002f},{zr - .014f,hy - .014f},{zr + .014f,hy - .014f}}, .012f, METAL, .003f);
            ring(zr - .008f, zr + .008f, hy, .0168f, .0104f, BLACK2);                                                   // tambor com furo
        }
        else if (a == 0) {
            float zf = id == PISTOL ? -.14f : id == 2 ? mz + .03f : hf + .03f, yf = id == 2 ? by + .014f : y - .006f;
            shape({{b - .02f,y},{b - .05f,y},{b - .045f,y + .024f},{b - .025f,y + .024f}}, .009f, DARK, .002f);
            shape({{zf + .008f,yf},{zf - .012f,yf},{zf - .004f,yf + .03f},{zf + .002f,yf + .03f}}, .004f, DARK, .001f);
        } else if (a == 1) {   // ponto rubi: tubo oco com lente transparente
            shape({{z + .03f,y},{z - .03f,y},{z - .025f,y + .01f},{z + .025f,y + .01f}}, .014f, METAL, .002f);
            ring(z + .016f, z - .016f, y + .034f, .027f, .022f, DARK);
            tube(z + .006f, z - .006f, y + .064f, .005f, STEEL, 8);
            glass(z - .012f, y + .034f, .022f, .022f, true);
        } else if (a == 2) {   // holo: moldura aberta e vidro transparente
            shape({{z + .045f,y},{z - .045f,y},{z - .045f,y + .013f},{z + .045f,y + .013f}}, .03f, METAL, .003f);
            for (float x : {-.029f, .029f}) { rlPushMatrix(); rlTranslatef(x, 0, 0);
                shape({{z + .008f,y + .012f},{z - .034f,y + .012f},{z - .028f,y + .068f},{z - .002f,y + .068f}}, .0035f, DARK, .002f); rlPopMatrix(); }
            shape({{z - .002f,y + .064f},{z - .028f,y + .064f},{z - .027f,y + .071f},{z - .004f,y + .071f}}, .032f, DARK, .003f);
            glass(z - .022f, y + .039f, .027f, .025f, false);
        } else if (a == 3) {
            for (float zz : {z + .035f, z - .045f}) shape({{zz + .01f,y},{zz - .01f,y},{zz - .007f,y + .03f},{zz + .007f,y + .03f}}, .01f, METAL, .002f);
            tube(z + .07f, z - .08f, y + .042f, .017f, DARK, 18); tube(z - .08f, z - .135f, y + .042f, .027f, DARK, 18);
            tube(z + .07f, z + .11f, y + .042f, .023f, DARK, 18); tube(z + .111f, z + .112f, y + .042f, .018f, {.3f,.45f,.7f}, 18);
            tube(z - .006f, z - .03f, y + .06f, .009f, STEEL, 10);
        } else if (a == 4) { // prisma 3x compacto
            for (float zz : {z + .045f, z - .055f}) {
                shape({{zz + .014f,y},{zz - .014f,y},{zz - .012f,y + .036f},{zz + .012f,y + .036f}}, .012f, METAL, .0025f);
                ring(zz + .002f, zz - .002f, y + .055f, .022f, .017f, BLACK2);
            }
            tube(z + .05f, z - .06f, y + .045f, .015f, DARK, 20);
            tube(z - .06f, z - .105f, y + .045f, .021f, METAL, 20);
            glass(z - .108f, y + .045f, .018f, .018f, true);
            tube(z + .05f, z + .075f, y + .045f, .019f, STEEL, 16);
        } else if (a >= 6) newSight(a, z, y);
        else { // reflex mini: corpo baixo e lente pequena
            shape({{z + .034f,y},{z - .034f,y},{z - .03f,y + .012f},{z + .03f,y + .012f}}, .016f, METAL, .002f);
            for (float x : {-.025f, .025f}) {
                rlPushMatrix(); rlTranslatef(x, 0, 0);
                shape({{z + .01f,y + .01f},{z - .026f,y + .01f},{z - .022f,y + .048f},{z + .006f,y + .048f}}, .0028f, DARK, .001f);
                rlPopMatrix();
            }
            glass(z - .02f, y + .031f, .022f, .018f, false);
            tube(z - .019f, z - .020f, y + .031f, .0025f, {.95f,.12f,.08f}, 8);
        }
    }
    if (want(SL_STOCK) && hasSlot(id, SL_STOCK)) {
        int a = att[SL_STOCK];
        if (a == 0 && id >= 12) { if (only == SL_STOCK || (id == 19 && !fpGun)) newStock(id, camo); }
        else if (a == 0 && (id == 8 || id == 9)) { if (!fpGun) { if (id == 8) umpStock(); else m4Stock(); } }
        else if (a == 0 && id >= 6) { if (!fpGun) classicStock(id); }   // coronha igual a da arma real
        else if (a == 0) { tube(b, b + .09f, .012f, .014f, METAL);
            shape({{b + .06f,.032f},{b + .23f,.026f},{b + .23f,-.012f},{b + .06f,-.008f}}, .019f, furn, .008f);
            shape({{b + .15f,-.006f},{b + .23f,-.008f},{b + .23f,-.085f},{b + .195f,-.08f}}, .019f, furn, .008f);
            shape({{b + .23f,.028f},{b + .248f,.026f},{b + .248f,-.087f},{b + .23f,-.087f}}, .02f, DARK, .004f); }
        if (a == 1) { tube(b, b + .22f, .022f, .008f, STEEL); shape({{b,-.012f},{b + .22f,-.07f},{b + .22f,-.058f},{b,.0f}}, .006f, STEEL, .002f);
            shape({{b + .21f,.034f},{b + .232f,.032f},{b + .232f,-.08f},{b + .21f,-.076f}}, .016f, DARK, .004f); }
        if (a == 2) { shape({{b,.03f},{b + .25f,.038f},{b + .25f,-.02f},{b,-.03f}}, .024f, furn, .01f);
            shape({{b + .09f,-.022f},{b + .25f,-.018f},{b + .25f,-.11f},{b + .19f,-.1f}}, .024f, furn, .01f);
            shape({{b + .05f,.036f},{b + .19f,.04f},{b + .18f,.058f},{b + .07f,.056f}}, .018f, DARK, .006f);
            shape({{b + .25f,.042f},{b + .275f,.04f},{b + .275f,-.112f},{b + .25f,-.112f}}, .026f, DARK, .006f); }
        if (a >= 4) newStockPart(a, b, furn);
        if (a == 3) { tube(b, b + .02f, .012f, .02f, METAL); shape({{b + .012f,.028f},{b - .15f,.028f},{b - .15f,.018f},{b + .012f,.018f}}, .031f, STEEL, .002f); }
    }
    if (want(SL_MAG)) {
        int a = att[SL_MAG]; float z = f.magZ, k = a == 1 ? 1.45f : 1.f;
        const Col mc = a == 3 ? Col{.55f,.38f,.14f} : POLY;
        if (id >= 12) newMag(id, a);
        else if ((id == 8 || id == 9 || id == 11) && a != 2) { if (id == 8) umpMag(a); else if (id == 9) m4Mag(a); else ramMag(a); }
        else if (id >= 6 && a != 2) classicMag(id, a);
        else if (id == PISTOL) {
            shape({{.04f,-.12f},{.082f,-.114f},{.09f,-.135f},{.048f,-.142f}}, .018f, mc, .004f);
            if (a == 1) shape({{.048f,-.138f},{.088f,-.133f},{.103f,-.18f},{.063f,-.186f}}, .014f, mc, .004f);
            if (a == 2) { shape({{.02f,-.14f},{.11f,-.135f},{.11f,-.17f},{.03f,-.18f}}, .03f, mc, .016f); }
        } else if (a == 2) {
            shape({{z + .02f,-.03f},{z - .03f,-.03f},{z - .03f,-.065f},{z + .02f,-.065f}}, .017f, mc);
            std::vector<P2> drum; for (int i = 0; i < 12; i++) drum.push_back({z - .005f + std::cos(i*.5236f)*.062f, -.11f + std::sin(i*.5236f)*.062f});
            shape(drum, .032f, mc, .012f);
            std::vector<P2> hub; for (int i = 0; i < 12; i++) hub.push_back({z - .005f + std::cos(i*.5236f)*.022f, -.11f + std::sin(i*.5236f)*.022f});
            shape(hub, .035f, STEEL, .004f);
        } else if (id == 2) {
            tube(FR[id].front, muzzleZ(id) + (a == 1 ? .02f : .12f), -.012f, .0165f, a == 3 ? mc : METAL);
            for (int i = 0; i < (a == 1 ? 6 : 4); i++) tube(b - .045f - i * .022f, b - .061f - i * .022f, -.042f, .008f, {.75f,.15f,.1f}, 10);
        } else if (id == 4) {
            float w = a == 1 ? .085f : .06f;
            shape({{z + w,-.032f},{z - w,-.032f},{z - w,-.032f - .11f*k},{z + w,-.032f - .11f*k}}, .036f, a == 3 ? mc : furn, .016f);
        } else {
            float bend = id == 0 ? .028f : id == 6 ? .034f : id == 7 ? 0.f : .004f, len = (id == 1 ? .15f : id == 3 ? .065f : id == 6 ? .15f : id == 7 ? .18f : .13f) * k;
            float y0 = -.03f, y1 = y0 - len / 2, y2 = y0 - len;
            shape({{z + .025f,y0},{z - .032f,y0},{z - .032f - bend*.4f,y1},{z + .025f - bend*.4f,y1}}, .014f, mc, .004f);
            shape({{z + .025f - bend*.4f,y1},{z - .032f - bend*.4f,y1},{z - .032f - bend*1.6f,y2},{z + .025f - bend*1.6f,y2}}, .014f, mc, .004f);
            shape({{z + .03f - bend*1.6f,y2},{z - .037f - bend*1.6f,y2},{z - .037f - bend*1.7f,y2 - .012f},{z + .03f - bend*1.7f,y2 - .012f}}, .017f, DARK, .003f);
        }
    }
    if (want(SL_MAG) && (id < 6 || id == 10)) magDetails(id, att[SL_MAG]);
    if (gunHi && want(SL_STOCK) && id != PISTOL && att[SL_STOCK] == 0 && id < 6)
        for (int i = 0; i < 9; i++) rect(FR[id].back + .2475f, FR[id].back + .2505f, .016f - i * .0115f, .011f - i * .0115f, .012f, .009f, DARK);
    if (want(SL_GRIP) && hasSlot(id, SL_GRIP)) {
        int a = att[SL_GRIP]; float z = f.handZ, y = id == 2 ? -.038f : id == 7 ? .008f : id == 6 ? -.012f : id == 13 || id == 18 ? -.008f : id == 16 ? -.026f : id == 19 ? -.026f : id == 21 ? -.015f : -.018f;
        if (a == 1) { shape({{z + .025f,y},{z - .025f,y},{z - .018f,y - .016f},{z + .018f,y - .016f}}, .016f, METAL, .003f);
            shape({{z + .016f,y - .014f},{z - .016f,y - .014f},{z - .012f,y - .085f},{z + .014f,y - .085f}}, .014f, POLY, .007f); }
        if (a == 2) shape({{z + .06f,y},{z - .05f,y},{z - .045f,y - .045f},{z - .02f,y - .048f}}, .016f, POLY, .006f);
        if (a == 3) { shape({{z + .02f,y},{z - .02f,y},{z - .015f,y - .016f},{z + .015f,y - .016f}}, .024f, METAL, .003f);
            for (float x : {-.026f, .026f}) { rlPushMatrix(); rlTranslatef(x, 0, 0);
                shape({{z + .006f,y - .012f},{z - .006f,y - .012f},{z - .07f,y - .12f},{z - .056f,y - .12f}}, .004f, STEEL, .001f);
                shape({{z - .05f,y - .118f},{z - .082f,y - .118f},{z - .082f,y - .128f},{z - .05f,y - .128f}}, .007f, DARK, .002f); rlPopMatrix(); } }
    }
    goldParts = false; themeParts = 0;
}
struct GunEntry { unsigned long long key; GeoCache geo; long tris; };
static std::vector<GunEntry*> gunCache;
static void gunSparkles(int id, int camo, int only) {
    if ((camo == CAMO_ASCENSAO || camo == CAMO_RUBY || camo == CAMO_MYTHIC) && only < 0 && gunHi)
        sparkles(muzzleZ(id), FR[id].back + .18f, camo == CAMO_RUBY ? 1 : camo == CAMO_MYTHIC ? 2 : 0);
}
static void drawGun(int id, const int* att, int camo, int only = -1) {
    if (!geoOk) { buildGun(id, att, camo, only); gunSparkles(id, camo, only); return; }
    const bool anim = att[SL_SIGHT] == 12 && (only < 0 || only == SL_SIGHT);
    if (anim && only == SL_SIGHT) { buildGun(id, att, camo, only); return; }
    unsigned long long key = (unsigned)id;
    for (int k = 0; k < NSLOT; k++) key = key * 16 + (only < 0 || only == k || k == SL_SIGHT || k == SL_STOCK ? att[k] & 15 : 0);
    key = key * 32 + camo; key = key * 8 + (only + 1); key = key * 4 + (gunHi ? 2 : 0) + (fpGun ? 1 : 0);
    GunEntry* e = nullptr;
    for (auto* g : gunCache) if (g->key == key) { e = g; break; }
    const double now = GetTime();
    if (!e) {
        e = new GunEntry(); e->key = key;
        const long before = gunTris;
        rlDrawRenderBatchActive(); camoTexture(camo);   // cria a textura fora da gravacao
        geoBeginRecord(); bakingGeo = true; skipSight = anim;
        buildGun(id, att, camo, only);
        bakingGeo = false; skipSight = false; geoEndRecord(e->geo);
        e->tris = gunTris - before; gunTris = before;
        gunCache.push_back(e);
        while (geoTris > 1800000 && gunCache.size() > 1) {   // limite de memoria: solta o menos usado
            int old = -1;
            for (int i = 0; i + 1 < (int)gunCache.size(); i++) if (old < 0 || gunCache[i]->geo.used < gunCache[old]->geo.used) old = i;
            if (old < 0 || gunCache[old]->geo.used > now - .5) break;
            geoFree(gunCache[old]->geo); delete gunCache[old]; gunCache.erase(gunCache.begin() + old);
        }
    }
    e->geo.used = now; gunTris += e->tris;
    float u = 0, v = 0, pulse, top; camoPulse(camo, pulse, top);
    if (camoColor(camo).pat) { camoTexture(camo); camoScroll(camo, u, v); }   // textura animada
    geoDraw(e->geo, u, v, pulse / top, 0, 0, 0, {1, 1, 1});
    if (anim) buildGun(id, att, camo, SL_SIGHT);
    gunSparkles(id, camo, only);
}
// ===================== PERSONAGENS =====================
// cilindro conico entre dois pontos
static float lodF = 1;   // menos poligonos nos soldados longe
static void limb(Vector3 a, Vector3 b, float ra, float rb, Col c, int seg = 16) {
    if (lodF < 1) seg = std::max(5, (int)(seg * lodF));
    float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z, len = std::sqrt(dx*dx + dy*dy + dz*dz); if (len <= 0) return;
    dx /= len; dy /= len; dz /= len;
    float ux = std::fabs(dy) < .9f ? -dz : 1, uy = 0, uz = std::fabs(dy) < .9f ? dx : 0;
    if (std::fabs(dy) >= .9f) { uy = -dx * dy; ux = 1 - dx * dx; uz = -dx * dz; }
    float ul = std::sqrt(ux*ux + uy*uy + uz*uz); ux /= ul; uy /= ul; uz /= ul;
    float vx = dy*uz - dz*uy, vy = dz*ux - dx*uz, vz = dx*uy - dy*ux;
    rlBegin(RL_QUADS);
    for (int i = 0; i < seg; i++) {
        float t0 = i * 6.28318f / seg, t1 = (i + 1) * 6.28318f / seg, tm = (t0 + t1) / 2;
        auto at = [&](Vector3 o, float r, float t) { float cs = std::cos(t) * r, sn = std::sin(t) * r; rlVertex3f(o.x + ux*cs + vx*sn, o.y + uy*cs + vy*sn, o.z + uz*cs + vz*sn); };
        lit(ux * std::cos(tm) + vx * std::sin(tm), uy * std::cos(tm) + vy * std::sin(tm), -(uz * std::cos(tm) + vz * std::sin(tm)), c);
        at(a, ra, t0); at(a, ra, t1); at(b, rb, t1); at(b, rb, t0);
    }
    rlEnd();
}
static void ball(Vector3 o, float r, Col c) {
    const int rings = lodF < 1 ? std::max(4, (int)(10 * lodF)) : 10, seg = 20;
    for (int i = 0; i < rings; i++) {
        float a = -1.5708f + 3.14159f * i / rings, b = -1.5708f + 3.14159f * (i + 1) / rings;
        limb({o.x, o.y + std::sin(a) * r, o.z}, {o.x, o.y + std::sin(b) * r, o.z}, std::cos(a) * r, std::cos(b) * r, c, seg);
    }
}
// soldado olhando para +z; h < 1 quando agachado; step balanca as pernas
static void drawSoldier(Col team, float h, float step, int weapon, const int* att, int camo, const int* cosmetics = nullptr, bool plating = false) {
    const Col skin = {.82f,.6f,.46f}, vest = {.2f,.22f,.18f};
    auto itemCol = [&](int cat, Col fallback) {
        if (!cosmetics || cosmetics[cat] < 0 || cosmetics[cat] >= 6) return fallback;
        Color c = cosmeticColor(cat, cosmetics[cat]); return Col{c.r/255.f,c.g/255.f,c.b/255.f};
    };
    const Col pants = itemCol(CAT_PANTS, {.22f,.23f,.2f});
    const Col boot = itemCol(CAT_SHOES, {.12f,.1f,.09f});
    const Col shirt = itemCol(CAT_SHIRT, team);
    float hip = .82f * h, chest = 1.32f * h, neck = 1.45f * h, head = 1.62f * h;
    for (float side : {-1.f, 1.f}) {   // pernas
        float swing = step * side * .22f, bend = (1 - h) * .5f;
        Vector3 top = {side * .11f, hip, 0}, knee = {side * .12f, hip * .52f, swing * .5f + bend}, foot = {side * .13f, .08f, swing};
        limb(top, knee, .11f, .085f, pants); ball(knee, .085f, vest); limb(knee, foot, .082f, .062f, pants);
        limb({foot.x, .06f, foot.z - .06f}, {foot.x, .05f, foot.z + .14f}, .068f, .055f, boot);
    }
    limb({0, hip - .04f, 0}, {0, hip + .2f * h, 0}, .17f, .16f, pants);
    limb({0, hip + .18f * h, 0}, {0, chest, 0}, .165f, .23f, shirt);
    limb({0, chest, 0}, {0, neck, 0}, .23f, .09f, shirt);
    limb({0, hip + .18f * h, .02f}, {0, chest - .02f, .02f}, .17f, .215f, vest);   // colete
    // Detalhes do uniforme: placas, cintas, bolsos, joelheiras e reforcos.
    const Col web = {.09f,.10f,.09f}, pouch = {.16f,.17f,.15f}, seam = {.32f,.33f,.29f};
    limb({-.145f, hip + .24f*h, .115f}, {-.205f, chest - .07f*h, .095f}, .025f, .022f, web, 12);
    limb({.145f, hip + .24f*h, .115f}, {.205f, chest - .07f*h, .095f}, .025f, .022f, web, 12);
    box(-.16f, hip + .23f*h, .17f, .105f, .13f, .065f, pouch.r,pouch.g,pouch.b);
    box(.055f, hip + .23f*h, .17f, .105f, .13f, .065f, pouch.r,pouch.g,pouch.b);
    box(-.16f, hip + .23f*h, .205f, .105f, .018f, .008f, seam.r,seam.g,seam.b);
    box(.055f, hip + .23f*h, .205f, .105f, .018f, .008f, seam.r,seam.g,seam.b);
    // ombreiras e placa frontal em camadas, mantendo poucos poligonos
    box(-.245f, chest - .055f*h, .015f, .15f, .105f, .19f, web.r,web.g,web.b);
    box(.095f, chest - .055f*h, .015f, .15f, .105f, .19f, web.r,web.g,web.b);
    box(-.105f, chest - .035f*h, .225f, .21f, .16f, .025f, seam.r,seam.g,seam.b);
    box(0, hip + .04f*h, .012f, .34f, .065f, .28f, web.r,web.g,web.b);
    for (float sx : {-.12f,.12f}) {
        ball({sx, hip*.52f, .018f}, .09f, web);
        box(sx-.035f, .11f, .035f, .07f, .025f, .20f, web.r,web.g,web.b);
    }
    for (float x : {-.1f, 0.f, .1f}) limb({x, hip + .2f * h, .19f}, {x, hip + .34f * h, .2f}, .042f, .042f, boot);
    limb({0, neck - .03f, 0}, {0, head - .05f, 0}, .065f, .065f, skin);
    ball({0, head, 0}, .125f, skin);
    // Cabeça e acessórios cosméticos: cabelo, chapéu e máscara.
    const Col hair = itemCol(CAT_HAIR, {.12f,.075f,.035f});
    if (!cosmetics || cosmetics[CAT_HAT] < 0) ball({0, head + .035f, -.012f}, .14f, team); // capacete padrão
    else {
        ball({0, head + .12f, -.015f}, .135f, itemCol(CAT_HAT, team));
        limb({-.13f, head + .055f, .02f}, {.13f, head + .055f, .02f}, .025f, .025f, itemCol(CAT_HAT, team));
    }
    if (cosmetics && cosmetics[CAT_HAIR] >= 0) {
        ball({0, head + .075f, -.035f}, .13f, hair);
        for (float sx : {-.09f,.09f}) limb({sx, head + .03f, -.02f}, {sx * 1.1f, head - .09f, -.015f}, .035f, .025f, hair);
    }
    if (cosmetics && cosmetics[CAT_MASK] >= 0) {
        Col mc = itemCol(CAT_MASK, {.12f,.12f,.14f});
        box(-.09f, head - .10f, .105f, .18f, .075f, .045f, mc.r, mc.g, mc.b);
    }
    for (float x : {-.045f, .045f}) ball({x, head, .118f}, .017f, boot);
    // mochila, radio e oculos no capacete
    box(-.14f, hip + .24f*h, -.30f, .28f, .30f*h, .12f, pouch.r, pouch.g, pouch.b);
    box(-.11f, hip + .28f*h, -.335f, .22f, .13f*h, .04f, web.r, web.g, web.b);
    limb({-.1f, chest, -.25f}, {-.12f, head + .2f, -.27f}, .007f, .004f, web, 6);
    box(-.085f, head + .055f, .105f, .17f, .045f, .045f, web.r, web.g, web.b);
    for (float x : {-.042f, .042f}) box(x - .028f, head + .063f, .15f, .056f, .03f, .006f, .35f, .65f, .75f);
    const float pk = plating ? std::fmod((float)GetTime() / PLATE_TIME, 1.f) : 0;
    for (float side : {-1.f, 1.f}) {   // bracos segurando a arma (ou a placa)
        Vector3 sh = {side * .23f, chest, 0}, elbow = {side * .27f, chest - .24f * h, .1f};
        Vector3 hand = side > 0 ? Vector3{.14f, chest - .24f * h, .28f} : Vector3{.06f, chest - .2f * h, .5f};
        if (plating) hand = side > 0 ? Vector3{.1f, chest - .06f * h, .27f} : Vector3{-.13f, chest + (.1f - .3f * std::min(1.f, pk * 1.4f)) * h, .3f};
        ball(sh, .09f, shirt); limb(sh, elbow, .078f, .062f, shirt); limb(elbow, hand, .06f, .045f, pants); ball(hand, .05f, web);
    }
    if (plating) {
        const float y = chest + (.13f - .3f * std::min(1.f, pk * 1.4f)) * h;
        if (pk < .75f) { box(-.11f, y - .12f, .26f, .22f, .24f, .03f, .2f, .215f, .22f); box(-.05f, y, .29f, .1f, .03f, .004f, .78f, .72f, .5f); }
    } else if (weapon >= 0 && weapon < NW) {
        const float keep = lodF; lodF = 1;
        rlPushMatrix(); rlTranslatef(.12f, chest - .14f * h, .28f); rlRotatef(180, 0, 1, 0); drawGun(weapon, att, camo); rlPopMatrix();
        lodF = keep;
    }
}
static void drawBomb() {
    if (!m.buy) return;
    int i, j; siteCell(i, j); float x = (i + .5f) * CELL, z = (j + .5f) * CELL;
    for (float o : {-1.4f, 1.3f}) { box(x - 1.4f, .02f, z + o, 2.8f, .01f, .1f, .9f, .75f, .1f); box(x + o, .02f, z - 1.4f, .1f, .01f, 2.8f, .9f, .75f, .1f); }
    if (!m.planted) return;
    box(m.bombX - .22f, 0, m.bombZ - .14f, .44f, .14f, .28f, .2f, .2f, .16f);
    for (float o : {-.14f, -.02f, .1f}) limb({m.bombX + o, .17f, m.bombZ - .12f}, {m.bombX + o, .17f, m.bombZ + .12f}, .04f, .04f, {.6f,.35f,.15f});
    if ((int)(m.bombT * 4) % 2 == 0) ball({m.bombX, .26f, m.bombZ}, .05f, {1,.1f,.05f});
}
// ===================== CENARIOS =====================
// Caixa presa na face de uma parede. dir: 0=+x 1=-x 2=+z 3=-z; u = posicao ao longo da face; out = quanto sai
static void onFace(float x, float z, int dir, float u, float y, float width, float height, float out, Col c) {
    if (dir == 0) box(x + CELL, y, z + u, out, height, width, c.r, c.g, c.b);
    if (dir == 1) box(x - out, y, z + u, out, height, width, c.r, c.g, c.b);
    if (dir == 2) box(x + u, y, z + CELL, width, height, out, c.r, c.g, c.b);
    if (dir == 3) box(x + u, y, z - out, width, height, out, c.r, c.g, c.b);
}
static float noise(int a, int b) { int n = (a * 73 + b * 179 + a * b * 31) % 101; return n / 101.f; }

static void feiraWall(int i, int j, int dir, bool fine) {   // casas coloridas com toldo
    static const Col paint[5] = {{.86f,.62f,.35f},{.78f,.38f,.28f},{.45f,.62f,.55f},{.86f,.78f,.52f},{.52f,.55f,.72f}};
    float x = i * CELL, z = j * CELL; const Col c = paint[(i / 3 + j / 3 * 2) % 5];
    onFace(x, z, dir, 0, 0, CELL, 4, .01f, c);
    onFace(x, z, dir, 0, 0, CELL, .5f, .03f, {c.r * .55f, c.g * .55f, c.b * .55f});
    onFace(x, z, dir, 0, 3.75f, CELL, .25f, .14f, {.55f,.25f,.16f});
    if (noise(i + dir, j) < .45f) {   // banca com toldo listrado
        for (int k = 0; k < 8; k++) {
            const Col st = k % 2 ? Col{.95f,.94f,.9f} : noise(i, j + dir) < .5f ? Col{.85f,.15f,.12f} : Col{.12f,.55f,.3f};
            onFace(x, z, dir, .1f + k * .35f, 2.35f, .35f, .08f, .7f, st);
            onFace(x, z, dir, .1f + k * .35f, 2.17f, .35f, .18f, .04f, st);
        }
        onFace(x, z, dir, .35f, .5f, 2.3f, 1.6f, .03f, {.2f,.13f,.09f});
        if (fine) for (int k = 0; k < 6; k++) onFace(x, z, dir, .45f + k * .37f, 1.0f, .28f, .26f, .12f, k % 3 == 0 ? Col{.95f,.55f,.08f} : k % 3 == 1 ? Col{.8f,.1f,.1f} : Col{.35f,.65f,.15f});
        onFace(x, z, dir, .3f, .9f, 2.4f, .1f, .22f, {.45f,.29f,.14f});
    } else {   // janela com venezianas
        onFace(x, z, dir, .95f, 1.5f, 1.1f, 1.3f, .04f, {.93f,.9f,.82f});
        onFace(x, z, dir, 1.05f, 1.6f, .9f, 1.1f, .06f, {.25f,.4f,.55f});
        if (fine) { onFace(x, z, dir, 1.47f, 1.6f, .06f, 1.1f, .08f, {.93f,.9f,.82f});
            for (float u : {.55f, 2.05f}) for (int k = 0; k < 5; k++) onFace(x, z, dir, u, 1.55f + k * .24f, .4f, .2f, .07f, {.2f,.35f,.25f});
            onFace(x, z, dir, .9f, 1.36f, 1.2f, .12f, .2f, {.55f,.25f,.16f}); }
    }
}
static void portoWall(int i, int j, int dir, bool fine) {   // conteineres empilhados
    static const Col paint[5] = {{.68f,.18f,.13f},{.12f,.35f,.6f},{.14f,.46f,.34f},{.82f,.52f,.1f},{.46f,.47f,.5f}};
    float x = i * CELL, z = j * CELL;
    for (int level = 0; level < 2; level++) {
        const Col c = paint[(int)(noise(i / 2 + level * 7, j / 2) * 5) % 5], d = {c.r * .65f, c.g * .65f, c.b * .65f};
        float y = level * 2.0f;
        onFace(x, z, dir, 0, y, CELL, 2.0f, .01f, c);
        onFace(x, z, dir, 0, y, CELL, .12f, .09f, d); onFace(x, z, dir, 0, y + 1.88f, CELL, .12f, .09f, d);
        onFace(x, z, dir, 0, y, .1f, 2.0f, .09f, d); onFace(x, z, dir, CELL - .1f, y, .1f, 2.0f, .09f, d);
        if (fine) for (int k = 0; k < 8; k++) onFace(x, z, dir, .22f + k * .34f, y + .14f, .14f, 1.72f, .05f, c);
        if (noise(i + level, j + dir) < .25f) {   // porta do conteiner
            for (float u : {.6f, 1.2f, 1.75f, 2.35f}) onFace(x, z, dir, u, y + .1f, .05f, 1.8f, .12f, {.75f,.76f,.78f});
            onFace(x, z, dir, 1.47f, y + .1f, .06f, 1.8f, .1f, d);
        } else if (fine && noise(i, j + level) > .7f) onFace(x, z, dir, .8f, y + 1.2f, 1.4f, .4f, .07f, {.92f,.92f,.9f});
    }
}
static void usinaWall(int i, int j, int dir, bool fine) {   // concreto, canos e faixas de perigo
    float x = i * CELL, z = j * CELL, v = noise(i, j) * .07f;
    onFace(x, z, dir, 0, 0, CELL, 4, .01f, {.56f - v,.57f - v,.55f - v});
    for (int k = 0; k < 8; k++) onFace(x, z, dir, k * .375f, .12f, .375f, .3f, .03f, k % 2 ? Col{.1f,.1f,.1f} : Col{.95f,.75f,.05f});
    onFace(x, z, dir, 0, 0, .06f, 4, .03f, {.38f,.39f,.38f}); onFace(x, z, dir, 0, 2.0f, CELL, .05f, .03f, {.38f,.39f,.38f});
    float kind = noise(i + dir * 3, j);
    if (kind < .4f) {   // tubulacao
        onFace(x, z, dir, 0, 2.9f, CELL, .24f, .3f, {.75f,.3f,.1f});
        onFace(x, z, dir, 0, 3.3f, CELL, .14f, .2f, {.2f,.45f,.65f});
        if (fine) for (float u : {.4f, 1.9f}) { onFace(x, z, dir, u, 2.84f, .12f, .36f, .36f, {.35f,.36f,.38f}); onFace(x, z, dir, u, .42f, .14f, 2.45f, .14f, {.45f,.47f,.5f}); }
    } else if (kind < .65f) {   // painel eletrico
        onFace(x, z, dir, .7f, .8f, 1.6f, 1.7f, .2f, {.3f,.36f,.38f});
        if (fine) { for (int k = 0; k < 4; k++) onFace(x, z, dir, .9f + k * .33f, 2.1f, .16f, .16f, .24f, k % 2 ? Col{.2f,.9f,.25f} : Col{.9f,.15f,.1f});
            for (int k = 0; k < 5; k++) onFace(x, z, dir, .95f, 1.0f + k * .17f, 1.1f, .06f, .23f, {.15f,.17f,.18f}); }
    } else {   // ventilacao
        onFace(x, z, dir, .55f, 2.2f, 1.9f, 1.2f, .08f, {.42f,.43f,.45f});
        if (fine) for (int k = 0; k < 6; k++) onFace(x, z, dir, .65f, 2.3f + k * .18f, 1.7f, .08f, .13f, {.2f,.21f,.23f});
    }
}
static void pedreiraWall(int i, int j, int dir, bool fine) { // placas de rocha e veios minerais
    float x = i * CELL, z = j * CELL, n = noise(i, j) * .12f;
    Col rock = {.48f - n, .43f - n * .8f, .35f - n * .6f};
    onFace(x, z, dir, 0, 0, CELL, 4, .02f, rock);
    for (int k = 0; k < 5; ++k) {
        float y = .28f + k * .72f;
        onFace(x, z, dir, 0, y, CELL, .045f, .07f, {.28f,.26f,.23f});
    }
    for (int k = 0; k < 4; ++k) {
        float u = .25f + noise(i + k, j + dir) * 2.25f;
        onFace(x, z, dir, u, .18f, .10f, 3.55f, .045f, {.34f,.31f,.27f});
    }
    if (fine) {
        for (int k = 0; k < 7; ++k) {
            float u = .18f + noise(i + k * 3, j + 9) * 2.45f;
            float y = .35f + noise(i + 4, j + k * 5) * 3.1f;
            onFace(x, z, dir, u, y, .12f + noise(i, j + k) * .22f, .08f, .10f, {.66f,.58f,.42f});
        }
        if (noise(i + dir, j + 17) > .62f)
            onFace(x, z, dir, .65f, .55f, 1.55f, .08f, .12f, {.83f,.66f,.30f});
    }
}
// ===================== CENARIOS COM A CARA DO NOME =====================
static bool cellIs(int i, int j, char c) { return i >= 0 && j >= 0 && i < MS && j < MS && MAPS[mapId][j][i] == c; }
static float extraHeight(int i, int j) {   // andares que aparecem acima do muro (so visual)
    const float n = noise(i * 3 + 1, j * 5 + 2);
    if (mapId == 4) return 1.f + n * 7.f;
    if (mapId == 10) return n < .25f ? 0.f : n < .65f ? 2.4f : 4.6f;
    return 0.f;
}
static void cidadeWall(int i, int j, int dir, bool fine) {   // lojas no terreo e predio de janelas em cima
    static const Col paint[5] = {{.70f,.68f,.64f},{.52f,.56f,.62f},{.66f,.45f,.36f},{.78f,.72f,.62f},{.40f,.44f,.50f}};
    const float x = i * CELL, z = j * CELL, top = 4 + extraHeight(i, j); const Col c = paint[(i / 2 + j / 2 * 3) % 5];
    onFace(x, z, dir, 0, 0, CELL, top, .012f, c);
    onFace(x, z, dir, .18f, .12f, 2.64f, 2.5f, .03f, {.16f,.17f,.19f});                       // vitrine
    onFace(x, z, dir, .3f, .35f, 1.5f, 2.1f, .045f, {.3f,.5f,.66f}); onFace(x, z, dir, 2.0f, .12f, .7f, 2.2f, .045f, {.24f,.3f,.36f});
    static const Col sign[4] = {{.85f,.12f,.1f},{.1f,.35f,.75f},{.95f,.68f,.08f},{.1f,.55f,.3f}};
    const Col s = sign[(i + j * 2 + dir) % 4];
    onFace(x, z, dir, .12f, 2.68f, 2.76f, .55f, .12f, s);
    if (fine) { for (int k = 0; k < 7; k++) onFace(x, z, dir, .35f + k * .34f, 2.82f, .2f, .26f, .135f, {.97f,.97f,.95f});
        onFace(x, z, dir, 1.0f, .35f, .05f, 2.1f, .06f, {.7f,.72f,.75f}); onFace(x, z, dir, 2.55f, 1.05f, .06f, .28f, .09f, {.85f,.85f,.88f}); }
    for (float y = 3.5f; y + 1.3f < top; y += 2.1f) for (float u : {.3f, 1.65f}) {
        onFace(x, z, dir, u, y, 1.05f, 1.3f, .03f, {.86f,.86f,.84f}); onFace(x, z, dir, u + .08f, y + .08f, .89f, 1.14f, .045f, noise((int)(y * 5) + i, j + (int)(u * 3) + dir) < .25f ? Col{.98f,.86f,.5f} : Col{.2f,.3f,.42f});
        if (fine) onFace(x, z, dir, u - .06f, y - .1f, 1.17f, .1f, .1f, {.55f,.55f,.56f});
    }
    onFace(x, z, dir, 0, top - .25f, CELL, .25f, .1f, {c.r * .6f, c.g * .6f, c.b * .6f});
}
static void baseWall(int i, int j, int dir, bool fine) {   // muro de concreto, sacos de areia, arame farpado
    const float x = i * CELL, z = j * CELL;
    onFace(x, z, dir, 0, 0, CELL, 4, .012f, {.46f,.47f,.38f});
    for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) {   // fiadas de sacos
        const float off = (r % 2) * .35f, u = k * .75f + off; if (u + .7f > CELL) continue;
        onFace(x, z, dir, u, r * .28f, .7f, .25f, .22f - r * .025f, noise(i + k, j + r) < .5f ? Col{.64f,.56f,.38f} : Col{.56f,.49f,.33f});
    }
    onFace(x, z, dir, 0, 1.16f, CELL, .06f, .05f, {.25f,.27f,.2f});
    onFace(x, z, dir, .06f, 0, .16f, 4, .08f, {.33f,.34f,.28f});
    if (noise(i + dir, j + 2) < .3f) { onFace(x, z, dir, .7f, 1.9f, 1.6f, .9f, .03f, {.22f,.3f,.16f}); onFace(x, z, dir, 1.3f, 2.15f, .4f, .4f, .045f, {.95f,.93f,.8f}); }
    else if (noise(i, j + dir) < .35f) { onFace(x, z, dir, 1.0f, 2.2f, 1.1f, .5f, .05f, {.07f,.07f,.07f}); if (fine) onFace(x, z, dir, .9f, 2.7f, 1.3f, .14f, .3f, {.36f,.37f,.3f}); }
    for (float y : {3.5f, 3.78f}) { onFace(x, z, dir, 0, y, CELL, .03f, .28f, {.5f,.5f,.52f}); if (fine) for (int k = 0; k < 9; k++) onFace(x, z, dir, .15f + k * .33f, y - .05f, .04f, .14f, .3f, {.65f,.65f,.68f}); }
}
static void fabricaWall(int i, int j, int dir, bool fine) {   // tijolo embaixo, chapa ondulada em cima, canos
    const float x = i * CELL, z = j * CELL;
    onFace(x, z, dir, 0, 0, CELL, 1.6f, .012f, {.62f,.31f,.22f});
    if (fine) for (int r = 0; r < 8; r++) { onFace(x, z, dir, 0, r * .2f, CELL, .025f, .018f, {.75f,.7f,.64f}); for (int k = 0; k < 6; k++) onFace(x, z, dir, k * .5f + (r % 2) * .25f, r * .2f, .025f, .2f, .018f, {.75f,.7f,.64f}); }
    onFace(x, z, dir, 0, 1.6f, CELL, 2.4f, .014f, {.5f,.55f,.58f});
    for (int k = 0; k < (fine ? 12 : 5); k++) onFace(x, z, dir, k * (fine ? .25f : .6f) + .04f, 1.6f, .11f, 2.4f, .045f, {.62f,.67f,.7f});
    onFace(x, z, dir, 0, 1.55f, CELL, .12f, .08f, {.9f,.66f,.05f});
    onFace(x, z, dir, 0, 3.15f, CELL, .22f, .2f, (i + j) % 2 ? Col{.8f,.22f,.12f} : Col{.18f,.45f,.62f});   // tubulacao
    if (fine) onFace(x, z, dir, 1.35f, 3.1f, .16f, .32f, .25f, {.35f,.36f,.38f});
    if (noise(i + dir, j + 4) < .28f) { onFace(x, z, dir, .7f, 1.85f, 1.6f, 1.05f, .06f, {.95f,.75f,.08f}); onFace(x, z, dir, .82f, 1.97f, 1.36f, .8f, .07f, {.12f,.12f,.12f}); if (fine) for (int k = 0; k < 4; k++) onFace(x, z, dir, .95f + k * .3f, 2.2f, .18f, .35f, .08f, {.95f,.75f,.08f}); }
    else if (noise(i, j + dir + 8) < .3f) { onFace(x, z, dir, .9f, 0, 1.2f, 2.2f, .06f, {.3f,.34f,.36f}); onFace(x, z, dir, 1.85f, 1.05f, .1f, .1f, .12f, {.85f,.8f,.3f}); }
}
static void condoWall(int i, int j, int dir, bool fine) {   // casas do condominio: parede clara, janela, porta e beiral
    static const Col paint[4] = {{.95f,.91f,.8f},{.87f,.91f,.95f},{.95f,.85f,.77f},{.91f,.93f,.87f}};
    const float x = i * CELL, z = j * CELL; const Col c = paint[(i / 3 + j / 3) % 4];
    onFace(x, z, dir, 0, 0, CELL, 4, .012f, c);
    onFace(x, z, dir, 0, 0, CELL, .35f, .04f, {.55f,.42f,.34f});
    if ((i + j + dir) % 3 == 0) {   // porta com degrau
        onFace(x, z, dir, .9f, 0, 1.2f, 2.3f, .04f, {.95f,.95f,.93f}); onFace(x, z, dir, 1.0f, 0, 1.0f, 2.2f, .06f, {.45f,.27f,.14f}); onFace(x, z, dir, 1.8f, 1.05f, .09f, .09f, .1f, {.9f,.78f,.3f});
        onFace(x, z, dir, .7f, 2.45f, 1.6f, .12f, .55f, {.68f,.3f,.19f}); onFace(x, z, dir, .75f, 0, 1.5f, .12f, .45f, {.6f,.6f,.6f});
    } else {
        onFace(x, z, dir, .55f, 1.05f, 1.9f, 1.4f, .04f, {.98f,.98f,.96f}); onFace(x, z, dir, .66f, 1.16f, 1.68f, 1.18f, .055f, {.32f,.56f,.72f});
        onFace(x, z, dir, 1.47f, 1.16f, .06f, 1.18f, .075f, {.98f,.98f,.96f}); onFace(x, z, dir, .45f, .92f, 2.1f, .13f, .2f, {.6f,.45f,.36f});
        if (fine) for (int k = 0; k < 9; k++) { onFace(x, z, dir, .55f + k * .21f, .62f, .16f, .28f, .17f, {.16f,.48f,.18f}); if (k % 2 == 0) onFace(x, z, dir, .58f + k * .21f, .86f, .09f, .09f, .2f, k % 4 ? Col{.95f,.25f,.35f} : Col{.98f,.85f,.2f}); }
    }
    onFace(x, z, dir, 0, 3.6f, CELL, .18f, .38f, {.7f,.3f,.19f}); onFace(x, z, dir, 0, 3.78f, CELL, .22f, .28f, {.62f,.25f,.16f});
}
static void aeroWall(int i, int j, int dir, bool fine) {   // terminal de vidro com pilares e placas
    const float x = i * CELL, z = j * CELL;
    onFace(x, z, dir, 0, 0, CELL, 4, .012f, {.86f,.88f,.9f});
    onFace(x, z, dir, .12f, .45f, 2.76f, 2.45f, .03f, {.3f,.56f,.74f});
    for (float u : {.1f, .99f, 1.95f, 2.84f}) onFace(x, z, dir, u, .4f, .07f, 2.55f, .06f, {.7f,.73f,.78f});
    onFace(x, z, dir, .1f, 1.65f, 2.8f, .07f, .06f, {.7f,.73f,.78f});
    if (fine) onFace(x, z, dir, .35f, .7f, .06f, 2.0f, .045f, {.7f,.86f,.94f});
    if ((i + j + dir) % 4 == 0) { onFace(x, z, dir, .5f, 3.05f, 2.0f, .55f, .09f, {.08f,.14f,.3f}); for (int k = 0; k < 6; k++) onFace(x, z, dir, .65f + k * .3f, 3.22f, .18f, .2f, .1f, {.98f,.82f,.15f}); }
    else onFace(x, z, dir, 0, 3.15f, CELL, .3f, .1f, {.12f,.3f,.62f});
    onFace(x, z, dir, 0, 3.72f, CELL, .28f, .16f, {.62f,.65f,.7f});
}
static void favelaWall(int i, int j, int dir, bool fine) {   // barraco: tijolo aparente ou pintura viva, janelas, portas e fios
    static const Col paint[8] = {{.74f,.37f,.22f},{.78f,.43f,.26f},{.95f,.82f,.3f},{.3f,.72f,.74f},{.92f,.5f,.6f},{.42f,.68f,.36f},{.9f,.88f,.82f},{.34f,.52f,.84f}};
    const float x = i * CELL, z = j * CELL, top = 4 + extraHeight(i, j);
    const int k0 = (int)(noise(i, j) * 97); const bool brick = k0 % 5 < 2; const Col c = paint[brick ? k0 % 2 : 2 + k0 % 6];
    onFace(x, z, dir, 0, 0, CELL, 4, .012f, c);
    if (brick && fine) for (int r = 0; r < 18; r++) { onFace(x, z, dir, 0, r * .22f, CELL, .022f, .018f, {.82f,.76f,.68f}); for (int k = 0; k < 6; k++) onFace(x, z, dir, k * .5f + (r % 2) * .25f, r * .22f, .022f, .22f, .018f, {.82f,.76f,.68f}); }
    if (!brick) onFace(x, z, dir, 0, 0, CELL, .8f, .025f, {c.r * .62f, c.g * .62f, c.b * .62f});
    const float n = noise(i + dir * 7, j + 3);
    if (n < .34f) { onFace(x, z, dir, .5f, 0, 1.05f, 2.15f, .05f, {.2f,.13f,.09f}); onFace(x, z, dir, .58f, .08f, .89f, 2.0f, .06f, n < .17f ? Col{.14f,.36f,.6f} : Col{.45f,.3f,.18f}); }
    const float wu = n < .34f ? 1.8f : .4f + n;
    onFace(x, z, dir, wu, 1.35f, .9f, .9f, .05f, {.9f,.9f,.86f}); onFace(x, z, dir, wu + .08f, 1.43f, .74f, .74f, .065f, {.13f,.18f,.26f});
    if (fine) for (int k = 1; k < 4; k++) onFace(x, z, dir, wu + .08f + k * .185f, 1.43f, .025f, .74f, .085f, {.55f,.56f,.58f});
    onFace(x, z, dir, 0, 2.55f, CELL, .2f, .1f, {.66f,.64f,.6f});   // beirada da laje
    for (float u : {.35f, 1.75f}) { onFace(x, z, dir, u, 2.95f, .8f, .8f, .05f, {.88f,.86f,.8f}); onFace(x, z, dir, u + .08f, 3.03f, .64f, .64f, .065f, noise((int)(u * 9) + i, j + dir) < .3f ? Col{.98f,.82f,.4f} : Col{.15f,.2f,.28f}); }
    if (fine && noise(i + 2, j + dir) < .35f) for (int k = 0; k < 4; k++) onFace(x, z, dir, .4f + k * .5f, 2.2f, .34f, .42f, .16f, paint[(k0 + k * 3) % 8]);   // roupa no varal
    if (top > 4) {
        onFace(x, z, dir, 0, 4, CELL, top - 4, .012f, paint[(k0 + 3) % 8]);
        for (float y = 4.6f; y + .9f < top; y += 2.2f) { onFace(x, z, dir, .9f + n, y, .85f, .85f, .05f, {.13f,.18f,.26f}); onFace(x, z, dir, .84f + n, y - .08f, .97f, .08f, .08f, {.9f,.9f,.86f}); }
        onFace(x, z, dir, 0, top - .15f, CELL, .15f, .1f, {.66f,.64f,.6f});
    }
}
static void roofCell(int i, int j, bool fine) {   // o que fica em cima das paredes
    const float x = i * CELL, z = j * CELL;
    if (mapId == 4) { const float top = 4 + extraHeight(i, j); box(x, top - .02f, z, CELL, .06f, CELL, .36f, .37f, .4f);
        if (noise(i + 5, j) < .25f) box(x + .8f, top, z + .8f, 1.3f, .7f, 1.1f, .7f, .72f, .74f); return; }
    if (mapId == 10) { const float top = 4 + extraHeight(i, j); box(x, top - .02f, z, CELL, .06f, CELL, .6f, .58f, .54f);
        if (noise(i + 9, j + 4) < .55f) { limb({x + 1.5f, top, z + 1.5f}, {x + 1.5f, top + 1.05f, z + 1.5f}, .75f, .82f, {.1f,.36f,.86f}, fine ? 12 : 6); limb({x + 1.5f, top + 1.05f, z + 1.5f}, {x + 1.5f, top + 1.22f, z + 1.5f}, .86f, .3f, {.2f,.52f,.96f}, fine ? 12 : 6); }
        else if (fine) { box(x + .3f, top, z + .3f, .12f, 1.3f, .12f, .25f, .25f, .27f); box(x + .1f, top + 1.2f, z + .3f, .55f, .05f, .05f, .2f, .2f, .22f); }
        return; }
    if (mapId == 7) { box(x, 3.98f, z, CELL, .2f, CELL, .66f, .27f, .17f); box(x + .35f, 4.18f, z + .35f, CELL - .7f, .35f, CELL - .7f, .72f, .31f, .2f); box(x + .85f, 4.53f, z + .85f, CELL - 1.7f, .3f, CELL - 1.7f, .66f, .27f, .17f); return; }
    if (mapId == 6) { box(x, 3.98f, z, CELL, .08f, CELL, .42f, .45f, .48f); for (int k = 0; k < 3; k++) box(x, 4.06f, z + k + .2f, CELL, .25f - k * .07f, .5f, .55f, .3f, .2f); return; }
    box(x, 3.98f, z, CELL, .06f, CELL, mapId == 5 ? .4f : .75f, mapId == 5 ? .41f : .77f, mapId == 5 ? .33f : .8f);
}
static void floorCell(int i, int j, bool fine) {
    const float x = i * CELL, z = j * CELL, n = noise(i, j) * .05f; const char t = MAPS[mapId][j][i];
    if (mapId == 4) {
        const bool walk = t == ',' || t == 'c' || t == '#';
        box(x, -.2f, z, CELL, .2f, CELL, walk ? .6f + n : .2f + n * .5f, walk ? .59f + n : .2f + n * .5f, walk ? .57f + n : .22f + n * .5f);
        if (walk && fine) { for (int k = 0; k < 3; k++) { box(x + k, 0, z, .025f, .008f, CELL, .45f, .45f, .44f); box(x, 0, z + k, CELL, .008f, .025f, .45f, .45f, .44f); } }
        if (!walk) { if (j == 8 && i % 2 == 0) box(x + .4f, 0, z + 1.45f, 2.2f, .01f, .12f, .95f, .78f, .15f);
            if (j == 7 || j == 13) { if (i % 6 == 2) for (int k = 0; k < 5; k++) box(x + .15f + k * .6f, 0, z + .2f, .32f, .011f, 2.6f, .92f, .92f, .9f); }   // faixa de pedestre
            if (fine && noise(i + 3, j) < .12f) limb({x + 1.5f, .004f, z + 1.5f}, {x + 1.5f, .012f, z + 1.5f}, .42f, .42f, {.12f,.12f,.13f}, 14); }
        else if (noise(i + 1, j + 6) < .07f) { box(x + 1.42f, 0, z + 1.42f, .14f, 3.2f, .14f, .2f, .2f, .22f); box(x + 1.2f, 3.2f, z + 1.3f, .6f, .14f, .4f, 1.f, .92f, .65f); }   // poste
    } else if (mapId == 5) {
        box(x, -.2f, z, CELL, .2f, CELL, .52f + n, .46f + n, .32f + n);
        if (fine) { for (int k = 0; k < 9; k++) box(x + noise(i + k, j) * 2.7f, 0, z + noise(i, j + k) * 2.7f, .18f, .02f, .14f, .42f, .37f, .27f);
            if (i == 6 || i == 13) for (int k = 0; k < 6; k++) { box(x + .7f, .002f, z + k * .5f, .45f, .006f, .24f, .34f, .3f, .2f); box(x + 1.8f, .002f, z + k * .5f, .45f, .006f, .24f, .34f, .3f, .2f); } }   // marcas de pneu
    } else if (mapId == 6) {
        box(x, -.2f, z, CELL, .2f, CELL, .44f + n, .45f + n, .45f + n);
        if (j == 8 || j == 12) box(x, 0, z + 1.4f, CELL, .01f, .16f, .95f, .75f, .06f);
        if (j == 7 || j == 13) for (int k = 0; k < 6; k++) box(x + k * .5f, 0, z + 1.2f, .25f, .011f, .5f, k % 2 ? .95f : .1f, k % 2 ? .75f : .1f, .06f);
        if (fine) { box(x, 0, z, CELL, .008f, .03f, .3f, .3f, .31f); box(x, 0, z, .03f, .008f, CELL, .3f, .3f, .31f);
            if (noise(i + 2, j + 2) < .1f) limb({x + 1.4f, .004f, z + 1.6f}, {x + 1.4f, .01f, z + 1.6f}, .7f, .7f, {.1f,.09f,.08f}, 14); }
    } else if (mapId == 7) {
        if (t == ',' || t == 'K') { box(x, -.2f, z, CELL, .2f, CELL, .66f + n, .62f + n, .58f + n); if (fine) for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) box(x + a * .75f + .03f, 0, z + b * .75f + .03f, .69f, .008f, .69f, .72f + noise(i + a, j + b) * .08f, .66f, .6f); }
        else if (t == 'w') { box(x, -.2f, z, CELL, .2f, CELL, .1f, .55f, .8f);
            if (fine) for (int k = 0; k < 4; k++) box(x + noise(i + k, j) * 2.2f, .004f, z + .3f + k * .7f, .8f, .006f, .07f, .65f, .9f, 1.f);
            if (!cellIs(i - 1, j, 'w')) box(x, 0, z, .22f, .08f, CELL, .92f, .9f, .85f); if (!cellIs(i + 1, j, 'w')) box(x + CELL - .22f, 0, z, .22f, .08f, CELL, .92f, .9f, .85f);
            if (!cellIs(i, j - 1, 'w')) box(x, 0, z, CELL, .08f, .22f, .92f, .9f, .85f); if (!cellIs(i, j + 1, 'w')) box(x, 0, z + CELL - .22f, CELL, .08f, .22f, .92f, .9f, .85f); }
        else { box(x, -.2f, z, CELL, .2f, CELL, .27f + n, .55f + n, .2f + n);
            if (fine) for (int k = 0; k < 26; k++) { const float px = x + noise(i * 3 + k, j) * 2.9f, pz = z + noise(i, j * 3 + k) * 2.9f; box(px, 0, pz, .03f, .09f + noise(k, i) * .07f, .03f, .2f, .48f, .15f); if (k % 13 == 0) box(px, .1f, pz, .08f, .05f, .08f, .98f, .9f, .3f); } }
    } else if (mapId == 9) {
        const bool apron = t == ',' || t == 'c' || t == 'A';
        box(x, -.2f, z, CELL, .2f, CELL, apron ? .62f + n : .3f + n, apron ? .63f + n : .31f + n, apron ? .64f + n : .33f + n);
        if (j == 9 && i < 4) box(x, 0, z + 1.4f, CELL, .01f, .2f, .98f, .8f, .1f);
        if (j == 7 || j == 11) box(x, 0, z + 1.45f, CELL, .01f, .1f, .98f, .8f, .1f);
        if (j == 17 && i % 2) box(x + .2f, 0, z + 1.35f, 2.6f, .011f, .3f, .95f, .95f, .92f);
        if (fine) { box(x, 0, z, CELL, .006f, .025f, .45f, .46f, .47f); box(x, 0, z, .025f, .006f, CELL, .45f, .46f, .47f); }
    } else if (mapId == 10) {
        box(x, -.2f, z, CELL, .2f, CELL, .55f + n, .52f + n, .48f + n);
        if (fine) { box(x + 1.3f, 0, z, .4f, .012f, CELL, .26f, .24f, .22f); for (int k = 0; k < 4; k++) box(x + 1.32f, .012f, z + k * .75f + .1f, .36f, .01f, .06f, .5f, .5f, .52f);   // valeta com grade
            for (int k = 0; k < 8; k++) box(x + noise(i + k, j) * 2.7f, 0, z + noise(i, j + k) * 2.7f, .16f, .014f, .12f, k % 4 == 0 ? .75f : .42f, .38f, k % 5 == 0 ? .6f : .32f);
            if (noise(i + 4, j + 8) < .14f) for (int k = 0; k < 6; k++) box(x + .1f, .01f * k, z + .2f + k * .2f, .9f, .1f, .2f, .6f, .58f, .54f); }   // degraus
        if (noise(i + 2, j + 7) < .16f) { const float y = 3.4f + noise(i, j) * .5f; for (int k = 0; k < 3; k++) box(x, y + k * .12f, z + .6f + k * .7f, CELL, .012f, .012f, .05f, .05f, .05f); }   // emaranhado de fios
    }
}
static void propCar(float x, float z, int i, int j, bool fine) {
    static const Col paint[5] = {{.8f,.1f,.08f},{.1f,.3f,.72f},{.9f,.9f,.92f},{.95f,.7f,.05f},{.14f,.15f,.17f}};
    const Col c = mapId == 5 ? Col{.3f,.37f,.2f} : mapId == 6 ? Col{.95f,.66f,.05f} : mapId == 9 ? Col{.95f,.8f,.1f} : paint[(i * 3 + j) % 5];
    box(x + .1f, .3f, z + .55f, 2.8f, .72f, 1.9f, c.r, c.g, c.b);
    if (mapId == 6) {   // empilhadeira
        box(x + .5f, 1.02f, z + .8f, 1.3f, .1f, 1.4f, .2f, .2f, .2f); for (float u : {.55f, 1.7f}) for (float v : {.85f, 2.05f}) box(x + u, 1.1f, z + v, .09f, 1.0f, .09f, .15f, .15f, .16f);
        box(x + .5f, 2.1f, z + .8f, 1.3f, .08f, 1.4f, c.r, c.g, c.b); box(x + 2.75f, .1f, z + .9f, .1f, 2.3f, .12f, .2f, .2f, .2f); box(x + 2.75f, .1f, z + 2.0f, .1f, 2.3f, .12f, .2f, .2f, .2f); box(x + 2.8f, .1f, z + .9f, .2f, .07f, 1.2f, .3f, .3f, .3f);
    } else {
        box(x + .75f, 1.02f, z + .65f, 1.45f, .62f, 1.7f, c.r * .85f, c.g * .85f, c.b * .85f);
        box(x + .72f, 1.14f, z + .75f, 1.51f, .38f, 1.5f, .35f, .55f, .68f); box(x + .85f, 1.14f, z + .63f, 1.25f, .38f, 1.74f, .35f, .55f, .68f);
        box(x + 2.9f, .62f, z + .65f, .04f, .2f, .4f, 1.f, .95f, .7f); box(x + 2.9f, .62f, z + 1.95f, .04f, .2f, .4f, 1.f, .95f, .7f);
        box(x + .06f, .62f, z + .65f, .04f, .2f, .4f, .9f, .1f, .08f); box(x + .06f, .62f, z + 1.95f, .04f, .2f, .4f, .9f, .1f, .08f);
    }
    for (float u : {.65f, 2.35f}) for (float v : {.55f, 2.45f}) { limb({x + u, .38f, z + v - .14f}, {x + u, .38f, z + v + .14f}, .37f, .37f, {.07f,.07f,.08f}, fine ? 14 : 7); limb({x + u, .38f, z + v - .15f}, {x + u, .38f, z + v + .15f}, .16f, .16f, {.6f,.62f,.65f}, 8); }
}
static void propBig(int i, int j, bool fine) {   // tanque, onibus, maquina ou a fuselagem do aviao
    const float x = i * CELL, z = j * CELL;
    if (mapId == 9) {
        const bool first = !cellIs(i - 1, j, 'A'), last = !cellIs(i + 1, j, 'A'); const Col white = {.93f,.94f,.96f}, blue = {.1f,.28f,.68f};
        const float a = x + (first ? 1.2f : 0), b = x + CELL - (last ? 1.2f : 0);
        limb({a, 1.45f, z + 1.5f}, {b, 1.45f, z + 1.5f}, 1.38f, 1.38f, white, fine ? 18 : 9);
        box(a, .95f, z + .1f, b - a, .3f, .03f, blue.r, blue.g, blue.b); box(a, .95f, z + 2.87f, b - a, .3f, .03f, blue.r, blue.g, blue.b);
        for (int k = 0; k < 3; k++) for (float v : {.13f, 2.84f}) box(a + .25f + k * .8f, 1.7f, z + v, .35f, .42f, .03f, .2f, .35f, .55f);
        box(x + 1.3f, 0, z + 1.3f, .2f, .4f, .4f, .3f, .3f, .32f);
        if (first) { limb({x + .05f, 1.35f, z + 1.5f}, {a, 1.45f, z + 1.5f}, .3f, 1.38f, white, 16); box(x + .5f, 1.75f, z + .75f, .7f, .35f, 1.5f, .12f, .18f, .26f); }
        if (last) { limb({b, 1.45f, z + 1.5f}, {x + CELL - .05f, 2.0f, z + 1.5f}, 1.38f, .25f, white, 16);
            rlBegin(RL_QUADS); rlColor4f(blue.r * dayR, blue.g * dayG, blue.b * dayB, 1); rlVertex3f(x + .6f, 2.7f, z + 1.5f); rlVertex3f(x + 2.2f, 2.5f, z + 1.5f); rlVertex3f(x + 3.0f, 5.6f, z + 1.5f); rlVertex3f(x + 2.2f, 5.6f, z + 1.5f); rlEnd(); }
        if (i == 9) for (float s : {-1.f, 1.f}) {   // asas passando por cima
            const float z0 = z + 1.5f + s * 1.2f, z1 = z + 1.5f + s * 11.f;
            rlBegin(RL_QUADS); rlColor4f(.74f * dayR, .76f * dayG, .8f * dayB, 1); rlVertex3f(x - .5f, 2.7f, z0); rlVertex3f(x + 3.4f, 2.7f, z0); rlVertex3f(x + 5.6f, 3.0f, z1); rlVertex3f(x + 4.4f, 3.0f, z1); rlEnd();
            limb({x + 1.6f, 2.25f, z + 1.5f + s * 5}, {x + 3.8f, 2.25f, z + 1.5f + s * 5}, .5f, .42f, {.5f,.52f,.56f}, 10); }
    } else if (mapId == 4) {   // onibus
        const bool first = !cellIs(i - 1, j, 'A'), last = !cellIs(i + 1, j, 'A'); const float a = x + (first ? .15f : 0), b = x + CELL - (last ? .15f : 0);
        box(a, .45f, z + .35f, b - a, 1.9f, 2.3f, .95f, .62f, .08f);
        for (int k = 0; k < 3; k++) { box(x + .2f + k * .95f, 1.45f, z + .32f, .75f, .6f, 2.36f, .25f, .42f, .56f); }
        box(a, .85f, z + .33f, b - a, .12f, 2.34f, .1f, .25f, .55f); box(a, 2.35f, z + .45f, b - a, .08f, 2.1f, .9f, .9f, .9f);
        for (float v : {.42f, 2.58f}) limb({x + 1.5f, .45f, z + v - .12f}, {x + 1.5f, .45f, z + v + .12f}, .45f, .45f, {.07f,.07f,.08f}, fine ? 14 : 8);
    } else if (mapId == 6) {   // maquina industrial
        box(x + .12f, 0, z + .12f, CELL - .24f, 1.7f, CELL - .24f, .24f, .46f, .5f); box(x + .08f, 0, z + .08f, CELL - .16f, .2f, CELL - .16f, .95f, .72f, .06f);
        limb({x + 1.5f, 1.7f, z + 1.5f}, {x + 1.5f, 2.4f, z + 1.5f}, .85f, .85f, {.62f,.65f,.68f}, fine ? 16 : 8); limb({x + 1.5f, 2.4f, z + 1.5f}, {x + 1.5f, 3.6f, z + 1.5f}, .2f, .2f, {.8f,.25f,.14f}, 8);
        for (float v : {.08f, 2.9f}) { box(x + .4f, 1.0f, z + v, .9f, .45f, .02f, .08f, .09f, .1f); for (int k = 0; k < 4; k++) box(x + 1.55f + k * .24f, 1.2f, z + v, .12f, .12f, .03f, k == 1 ? .1f : .95f, k == 2 ? .15f : .8f, .1f); }
    } else {   // tanque de guerra (ocupa 2x2 quadrados; desenhado a partir do primeiro)
        const Col g = {.3f,.37f,.2f}, d = {.22f,.27f,.15f};
        box(x + .1f, .0f, z + .1f, CELL - (cellIs(i + 1, j, 'A') ? .1f : .2f), 1.0f, CELL - (cellIs(i, j + 1, 'A') ? .1f : .2f), g.r, g.g, g.b);
        const bool origin = !cellIs(i - 1, j, 'A') && !cellIs(i, j - 1, 'A') && cellIs(i + 1, j, 'A') && cellIs(i, j + 1, 'A');
        for (float v : {cellIs(i, j - 1, 'A') ? 2.55f : .0f}) { box(x + .02f, 0, z + v, CELL - .04f, .8f, .45f, .09f, .09f, .08f); for (int k = 0; k < 3; k++) limb({x + .5f + k, .38f, z + v - .02f}, {x + .5f + k, .38f, z + v + .47f}, .34f, .34f, {.16f,.18f,.11f}, fine ? 12 : 6); }
        if (origin) {
            box(x + 1.4f, 1.0f, z + 1.4f, 3.2f, 1.4f, 3.2f, d.r, d.g, d.b); box(x + 2.3f, 2.4f, z + 2.3f, 1.2f, .3f, 1.2f, g.r, g.g, g.b);
            limb({x + 4.5f, 1.8f, z + 3}, {x + 8.2f, 1.9f, z + 3}, .22f, .18f, d, 12); limb({x + 8.0f, 1.89f, z + 3}, {x + 8.5f, 1.9f, z + 3}, .27f, .27f, {.14f,.16f,.1f}, 12);
            box(x + 2.0f, 2.4f, z + 2.0f, .06f, 1.6f, .06f, .1f, .1f, .1f);
        }
    }
}
static void propCover(int i, int j, bool fine) {   // cobertura de 1,1 m com a cara do lugar
    const float x = i * CELL, z = j * CELL;
    if (mapId == 4) {   // cacamba de lixo
        box(x + .2f, .15f, z + .4f, 2.6f, .9f, 2.2f, .1f, .42f, .28f); box(x + .12f, 1.0f, z + .32f, 2.76f, .1f, 2.36f, .07f, .3f, .2f);
        for (float u : {.5f, 1.5f, 2.5f}) box(x + u - .06f, .2f, z + .37f, .12f, .75f, 2.26f, .08f, .34f, .23f);
    } else if (mapId == 5) {   // caixas de municao e sacos
        for (int k = 0; k < 4; k++) { const float u = x + .15f + (k % 2) * 1.4f, v = z + .15f + (k / 2) * 1.4f, h = k == 3 ? .55f : 1.08f;
            box(u, 0, v, 1.3f, h, 1.3f, .33f, .39f, .2f); box(u - .02f, h * .7f, v - .02f, 1.34f, .08f, 1.34f, .2f, .24f, .12f); if (fine) box(u + .35f, h * .3f, v + 1.3f, .6f, .14f, .02f, .95f, .85f, .2f); }
    } else if (mapId == 6) {   // paletes com caixas
        for (float y : {0.f, .55f}) { box(x + .12f, y, z + .12f, 2.76f, .12f, 2.76f, .5f, .36f, .18f); for (int a = 0; a < 2; a++) for (int b = 0; b < 2; b++) box(x + .22f + a * 1.33f, y + .12f, z + .22f + b * 1.33f, 1.23f, .41f, 1.23f, .72f, .55f, .32f); }
        if (fine) box(x + .5f, .8f, z + 2.79f, .5f, .2f, .02f, .9f, .9f, .9f);
    } else if (mapId == 7) {   // canteiro com arbustos
        box(x + .15f, 0, z + .15f, 2.7f, .5f, 2.7f, .68f, .42f, .3f);
        for (int k = 0; k < 4; k++) ball({x + .85f + (k % 2) * 1.3f, .72f, z + .85f + (k / 2) * 1.3f}, .55f, {.13f, .42f + noise(i + k, j) * .14f, .15f});
        if (fine) for (int k = 0; k < 10; k++) box(x + .4f + noise(i + k, j) * 2.2f, 1.15f, z + .4f + noise(i, j + k) * 2.2f, .12f, .1f, .12f, .95f, k % 2 ? .3f : .85f, .35f);
    } else if (mapId == 9) {   // carrinho de malas
        box(x + .2f, .25f, z + .4f, 2.6f, .14f, 2.2f, .55f, .57f, .6f); static const Col bag[4] = {{.75f,.12f,.1f},{.1f,.2f,.45f},{.12f,.12f,.13f},{.35f,.5f,.2f}};
        for (int k = 0; k < 6; k++) box(x + .35f + (k % 3) * .82f, .39f + (k % 2) * .06f, z + .55f + (k / 3) * .98f, .74f, .55f + noise(i + k, j) * .12f, .9f, bag[(k + i) % 4].r, bag[(k + i) % 4].g, bag[(k + i) % 4].b);
        for (float u : {.5f, 2.5f}) for (float v : {.45f, 2.55f}) limb({x + u, .18f, z + v - .08f}, {x + u, .18f, z + v + .08f}, .18f, .18f, {.08f,.08f,.08f}, 8);
    } else {   // favela: blocos de tijolo, tambor azul e botijao
        for (int r = 0; r < 4; r++) for (int k = 0; k < 4; k++) box(x + .15f + k * .5f + (r % 2) * .12f, r * .27f, z + .3f, .46f, .25f, .9f, .72f + noise(i + k, j + r) * .1f, .34f, .2f);
        limb({x + .9f, 0, z + 2.1f}, {x + .9f, 1.08f, z + 2.1f}, .55f, .55f, {.1f,.34f,.8f}, fine ? 14 : 8);
        limb({x + 2.25f, 0, z + 1.9f}, {x + 2.25f, .8f, z + 1.9f}, .34f, .34f, {.55f,.58f,.62f}, 10); ball({x + 2.25f, .82f, z + 1.9f}, .33f, {.55f,.58f,.62f}); limb({x + 2.25f, 1.1f, z + 1.9f}, {x + 2.25f, 1.22f, z + 1.9f}, .1f, .1f, {.85f,.6f,.1f}, 8);
    }
}
static void themedScenery() {   // o que aparece em volta do mapa
    const float S = MS * CELL, mid = S / 2;
    if (mapId == 4) {
        box(-90, -.4f, -90, S + 180, .1f, S + 180, .22f, .22f, .24f);
        for (int k = 0; k < 44; k++) {
            const float a = k * .1428f, d = k % 2 ? 50.f : 72.f, x = mid + std::cos(a) * d, z = mid + std::sin(a) * d, h = 14 + noise(k, 4) * (k % 2 ? 22.f : 40.f);
            const Col c = {.35f + noise(k, 2) * .3f, .4f + noise(k, 5) * .2f, .46f + noise(k, 6) * .2f};
            box(x - 4, 0, z - 4, 8, h, 8, c.r, c.g, c.b);
            for (float y = 3; y < h - 1; y += 3) { box(x - 3.4f, y, z - 4.05f, 6.8f, 1.3f, .05f, .16f, .28f, .42f); box(x - 3.4f, y, z + 4, 6.8f, 1.3f, .05f, .16f, .28f, .42f); box(x - 4.05f, y, z - 3.4f, .05f, 1.3f, 6.8f, .14f, .24f, .38f); box(x + 4, y, z - 3.4f, .05f, 1.3f, 6.8f, .14f, .24f, .38f); }
            box(x - 1.5f, h, z - 1.5f, 3, 2, 3, .5f, .52f, .55f); if (k % 5 == 0) box(x - .15f, h + 2, z - .15f, .3f, 7, .3f, .7f, .1f, .1f);
        }
    } else if (mapId == 5) {
        box(-90, -.4f, -90, S + 180, .1f, S + 180, .44f, .4f, .27f);
        for (float x : {-7.f, S + 7.f}) for (float z : {-7.f, S + 7.f}) {   // torres de vigia
            for (float ox : {-1.6f, 1.4f}) for (float oz : {-1.6f, 1.4f}) box(x + ox, 0, z + oz, .22f, 8, .22f, .36f, .3f, .2f);
            box(x - 2.2f, 8, z - 2.2f, 4.4f, .3f, 4.4f, .4f, .34f, .22f); box(x - 2.2f, 8.3f, z - 2.2f, 4.4f, 1, .2f, .3f, .36f, .2f); box(x - 2.2f, 8.3f, z + 2, 4.4f, 1, .2f, .3f, .36f, .2f);
            box(x - 2.6f, 10.8f, z - 2.6f, 5.2f, .4f, 5.2f, .24f, .3f, .17f); for (float ox : {-2.f, 1.85f}) box(x + ox, 8.3f, z - 2, .14f, 2.5f, .14f, .25f, .22f, .15f); box(x - .4f, 9, z - .4f, .8f, .8f, .8f, 1.f, .95f, .7f); }
        for (int k = 0; k < 4; k++) { const float x = 2 + k * 15.f, z = -19;   // barracas
            box(x, 0, z, 11, 2.2f, 7, .32f, .38f, .22f); limb({x + .2f, 2.2f, z + 3.5f}, {x + 10.8f, 2.2f, z + 3.5f}, 3.6f, 3.6f, {.36f,.43f,.26f}, 10); box(x + 4.5f, 0, z + 7, 2, 2, .1f, .14f, .16f, .1f); }
        for (int k = 0; k < 3; k++) { const float x = 6 + k * 18.f, z = S + 14;   // helicopteros e tanques parados
            box(x, .6f, z, 5.5f, 1.3f, 3.2f, .3f, .36f, .2f); box(x + 1.4f, 1.9f, z + .6f, 2.4f, .9f, 2, .26f, .31f, .17f); limb({x + 3.8f, 2.3f, z + 1.6f}, {x + 7.6f, 2.4f, z + 1.6f}, .22f, .18f, {.22f,.26f,.15f}, 10); box(x - .2f, 0, z - .3f, 5.9f, .9f, .6f, .08f, .08f, .07f); box(x - .2f, 0, z + 2.9f, 5.9f, .9f, .6f, .08f, .08f, .07f); }
        box(S + 20, 0, mid, .4f, 13, .4f, .6f, .6f, .62f); box(S + 20.4f, 10.2f, mid + .1f, 4.5f, 2.8f, .08f, .15f, .55f, .2f); box(S + 21.7f, 10.9f, mid + .06f, 1.8f, 1.4f, .16f, .98f, .85f, .1f);
    } else if (mapId == 6) {
        box(-90, -.4f, -90, S + 180, .1f, S + 180, .36f, .36f, .36f);
        for (int k = 0; k < 5; k++) { const float x = -8 + k * 16.f; box(x, 0, -30, 13, 9, 14, .55f, .3f, .22f); for (int s = 0; s < 3; s++) { box(x + s * 4.3f, 9, -30, 2.2f, 2.6f, 14, .42f, .46f, .5f); box(x + s * 4.3f + 2.2f, 9, -30, 2.1f, 1.2f, 14, .42f, .46f, .5f); } for (int w = 0; w < 4; w++) box(x + 1 + w * 3.f, 3.5f, -15.95f, 1.8f, 2.4f, .05f, .9f, .8f, .45f); }
        for (float x : {4.f, 24.f, 44.f}) { limb({x, 0, S + 13}, {x, 30, S + 13}, 2.2f, 1.5f, {.6f,.3f,.22f}, 14); limb({x, 25, S + 13}, {x, 27, S + 13}, 1.75f, 1.7f, {.92f,.9f,.88f}, 14); for (int k = 0; k < 4; k++) ball({x + k * 1.6f, 31.5f + k * 2.2f, S + 13 + k}, 1.6f + k * .7f, {.72f - k * .03f, .72f - k * .03f, .74f}); }
        for (float z : {8.f, 30.f, 52.f}) { limb({S + 15, 0, z}, {S + 15, 11, z}, 5, 5, {.74f,.76f,.8f}, 18); limb({S + 15, 11, z}, {S + 15, 13, z}, 5, 1, {.6f,.62f,.66f}, 18); box(S + 8, 7, z - .4f, 3, .8f, .8f, .8f, .24f, .14f); }
        for (float x = -6; x < S + 8; x += 10) { box(x, 0, -9, .4f, 6.4f, .4f, .9f, .68f, .08f); limb({x, 6.4f, -9}, {x + 10, 6.4f, -9}, .45f, .45f, {.2f,.5f,.66f}, 8); }
    } else if (mapId == 7) {
        box(-90, -.4f, -90, S + 180, .1f, S + 180, .28f, .54f, .2f);
        for (int k = 0; k < 20; k++) {
            const float a = k * .314f, x = mid + std::cos(a) * 48, z = mid + std::sin(a) * 48, h = 5 + noise(k, 9) * 2;
            static const Col paint[4] = {{.95f,.9f,.78f},{.85f,.9f,.95f},{.95f,.84f,.75f},{.9f,.93f,.86f}}; const Col c = paint[k % 4];
            box(x - 4, 0, z - 3.5f, 8, h, 7, c.r, c.g, c.b); limb({x, h, z}, {x, h + 3.2f, z}, 6.4f, .2f, {.68f,.28f,.18f}, 4);
            for (float u : {-2.6f, 1.2f}) for (float y : {1.f, 3.4f}) { box(x + u, y, z - 3.56f, 1.4f, 1.1f, .06f, .3f, .52f, .68f); box(x + u, y, z + 3.5f, 1.4f, 1.1f, .06f, .3f, .52f, .68f); }
            const float tx = mid + std::cos(a + .157f) * 41, tz = mid + std::sin(a + .157f) * 41;
            limb({tx, 0, tz}, {tx, 4, tz}, .22f, .16f, {.5f,.38f,.22f}, 7); for (int f = 0; f < 6; f++) limb({tx, 4, tz}, {tx + std::cos(f * 1.05f) * 2.2f, 3.4f, tz + std::sin(f * 1.05f) * 2.2f}, .3f, .04f, {.14f,.5f,.16f}, 5);
        }
        box(mid - 7, 0, -5, 3, 4.4f, 3, .92f, .9f, .84f); box(mid + 4, 0, -5, 3, 4.4f, 3, .92f, .9f, .84f); box(mid - 7, 4.4f, -5.2f, 14, .9f, 3.4f, .68f, .28f, .18f);   // portaria
    } else if (mapId == 9) {
        box(-110, -.4f, -110, S + 220, .1f, S + 220, .42f, .55f, .28f);
        box(-90, -.28f, S + 14, S + 180, .05f, 22, .2f, .21f, .23f); for (float x = -84; x < S + 84; x += 10) box(x, -.22f, S + 24.6f, 5, .02f, .8f, .94f, .94f, .9f);
        for (float x : {-24.f, S + 24.f}) for (float z : {10.f, 40.f}) { box(x - 9, 0, z - 10, 18, 7, 20, .66f, .69f, .74f); limb({x, 7, z - 10}, {x, 7, z + 10}, 9, 9, {.56f,.6f,.66f}, 12); box(x + (x < 0 ? 9.f : -9.1f), 0, z - 6, .1f, 5.5f, 12, .2f, .22f, .26f); }
        box(mid - 2.5f, 0, -24, 5, 22, 5, .86f, .86f, .84f); box(mid - 5, 22, -26.5f, 10, 4, 10, .3f, .56f, .72f); box(mid - 5.4f, 26, -27, 10.8f, .6f, 11, .4f, .42f, .46f); box(mid - .15f, 26.6f, -21.6f, .3f, 5, .3f, .85f, .1f, .1f);
        for (int k = 0; k < 2; k++) { const float x = 6 + k * 40.f, z = S + 25; limb({x, 3, z}, {x + 18, 3, z}, 2, 2, {.94f,.95f,.97f}, 14); limb({x + 18, 3, z}, {x + 22, 2.8f, z}, 2, .3f, {.94f,.95f,.97f}, 14); limb({x, 3, z}, {x - 5, 4, z}, 2, .3f, {.94f,.95f,.97f}, 14); limb({x + 9, 2.4f, z}, {x + 5, 2.6f, z - 12}, .6f, .2f, {.6f,.62f,.66f}, 6); limb({x + 9, 2.4f, z}, {x + 5, 2.6f, z + 12}, .6f, .2f, {.6f,.62f,.66f}, 6); limb({x - 2, 4, z}, {x - 5, 10, z}, .8f, .25f, {.1f,.28f,.68f}, 6); }
    } else if (mapId == 10) {
        box(-90, -.4f, -90, S + 180, .1f, S + 180, .46f, .42f, .36f);
        static const Col paint[8] = {{.74f,.37f,.22f},{.78f,.43f,.26f},{.95f,.82f,.3f},{.3f,.72f,.74f},{.92f,.5f,.6f},{.42f,.68f,.36f},{.9f,.88f,.82f},{.34f,.52f,.84f}};
        for (int ring = 0; ring < 9; ring++) for (int k = 0; k < 60; k++) {   // o morro: barraco sobre barraco
            const float a = k * .10472f + ring * .051f, d = 36 + ring * 5.4f + noise(k, ring) * 3;
            const float rise = std::max(0.f, std::sin(a - .2f)) * ring * 3.4f + ring * .5f;   // sobe mais de um lado
            const float x = mid + std::cos(a) * d, z = mid + std::sin(a) * d, w = 3.4f + noise(k, ring + 3) * 2, h = 3 + noise(ring, k) * 3;
            const int pick = (int)(noise(k * 7, ring * 3) * 97); const Col c = paint[pick % 3 ? pick % 2 : pick % 8];
            box(x - w / 2, 0, z - w / 2, w, rise + h, w, c.r, c.g, c.b);
            const float fx = -std::cos(a), fz = -std::sin(a), wx = x + fx * (w / 2 + .04f), wz = z + fz * (w / 2 + .04f);
            box(wx - .5f, rise + 1.2f, wz - .5f, 1, .9f, 1, .12f, .16f, .24f);
            box(x - w / 2 - .06f, rise + h, z - w / 2 - .06f, w + .12f, .18f, w + .12f, .62f, .6f, .56f);
            if (pick % 3 == 0) limb({x, rise + h + .18f, z}, {x, rise + h + 1.2f, z}, .7f, .75f, {.1f,.36f,.86f}, 7);
        }
        for (int k = 0; k < 9; k++) { const float x = mid - 70 + k * 17.f, h = 32 + noise(k, 31) * 26; limb({x, 0, mid + 112}, {x + 6, h, mid + 118}, 22, 4 + noise(k, 8) * 7, {.2f + noise(k, 2) * .08f, .36f, .22f}, 12); }   // montanhas com mata
        limb({mid + 40, 20, mid + 116}, {mid + 46, 70, mid + 118}, 16, 8, {.42f,.4f,.38f}, 14);   // o pao de pedra atras
        for (int k = 0; k < 14; k++) { const float z = noise(k, 41) * S, y = 5.2f + noise(k, 43) * 2; box(-2, y, z, S + 4, .015f, .015f, .05f, .05f, .05f); if (k % 3 == 0) box(noise(k, 47) * S, y, -2, .015f, .015f, S + 4, .05f, .05f, .05f); }
    }
}
static void crateCell(int i, int j, bool fine) {   // cobertura baixa (altura 1.1)
    float x = i * CELL, z = j * CELL;
    if ((mapId >= 4 && mapId <= 7) || mapId == 9 || mapId == 10) { propCover(i, j, fine); return; }
    if (mapId == 0) {   // banca de frutas
        box(x + .05f, 0, z + .05f, CELL - .1f, .85f, CELL - .1f, .5f, .33f, .16f);
        for (int k = 1; k < 4; k++) box(x + .02f, k * .2f, z + .02f, CELL - .04f, .03f, CELL - .04f, .32f, .2f, .1f);
        static const Col fruit[4] = {{.95f,.55f,.06f},{.82f,.1f,.08f},{.4f,.68f,.12f},{.95f,.82f,.12f}};
        for (int a = 0; a < 2; a++) for (int b = 0; b < 2; b++) {
            float bx = x + .2f + a * 1.35f, bz = z + .2f + b * 1.35f; const Col f = fruit[(i + j + a * 2 + b) % 4];
            box(bx, .85f, bz, 1.25f, .1f, 1.25f, .66f, .48f, .24f);
            for (int u = 0; u < 4; u++) for (int v = 0; v < 4; v++) {
                Vector3 o = {bx + .18f + u * .3f, 1.02f, bz + .18f + v * .3f};
                if (fine) ball(o, .13f, f); else if ((u + v) % 2 == 0) box(o.x - .13f, .93f, o.z - .13f, .26f, .18f, .26f, f.r, f.g, f.b);
            }
        }
    } else if (mapId == 1) {   // caixote de carga
        box(x + .08f, 0, z + .08f, CELL - .16f, 1.08f, CELL - .16f, .62f, .45f, .23f);
        for (int d = 0; d < 4; d++) {
            float fx = x + .08f, fz = z + .08f, sz = CELL - .16f;
            for (int k = 0; k <= 10; k++) {   // travas em X
                float u = k * (sz - .22f) / 10, y = .04f + k * .09f;
                for (float yy : {y, .94f - y + .04f}) {
                    if (d == 0) box(fx + u, yy, fz - .03f, .24f, .1f, .03f, .42f, .28f, .13f);
                    if (d == 1) box(fx + u, yy, fz + sz, .24f, .1f, .03f, .42f, .28f, .13f);
                    if (d == 2) box(fx - .03f, yy, fz + u, .03f, .1f, .24f, .42f, .28f, .13f);
                    if (d == 3) box(fx + sz, yy, fz + u, .03f, .1f, .24f, .42f, .28f, .13f);
                }
            }
        }
        for (float y : {0.f, 1.0f}) box(x + .03f, y, z + .03f, CELL - .06f, .1f, CELL - .06f, .36f, .24f, .12f);
    } else if (mapId == 3) { // pilha de pedras como cobertura baixa
        box(x + .12f, 0, z + .12f, CELL - .24f, .18f, CELL - .24f, .36f, .33f, .26f);
        for (int k = 0; k < 8; ++k) {
            float bx = x + .35f + noise(i + k, j) * 2.1f;
            float bz = z + .35f + noise(i, j + k) * 2.1f;
            float r = .28f + noise(i + k, j + k) * .22f;
            ball({bx, .28f + r * .55f, bz}, r, k % 2 ? Col{.48f,.43f,.35f} : Col{.57f,.50f,.40f});
        }
    } else {   // tambores sobre base de concreto
        box(x + .05f, 0, z + .05f, CELL - .1f, .25f, CELL - .1f, .45f, .45f, .43f);
        for (int a = 0; a < 3; a++) for (int b = 0; b < 3; b++) {
            float bx = x + .55f + a * .95f, bz = z + .55f + b * .95f;
            const Col c = noise(i + a, j + b) < .5f ? Col{.9f,.7f,.08f} : Col{.15f,.4f,.55f};
            limb({bx, .25f, bz}, {bx, 1.1f, bz}, .43f, .43f, c, 10);
            if (fine) for (float y : {.45f, .85f}) limb({bx, y, bz}, {bx, y + .07f, bz}, .46f, .46f, {.2f,.2f,.2f}, 10);
            limb({bx, 1.1f, bz}, {bx, 1.11f, bz}, .4f, .01f, {c.r * .6f, c.g * .6f, c.b * .6f}, 10);
        }
    }
}
static void scenery() {   // paisagem em volta do mapa
    float S = MS * CELL;
    if ((mapId >= 4 && mapId <= 7) || mapId == 9 || mapId == 10) { themedScenery(); return; }
    if (mapId == 8) { // AMAZONIA: arvores altas e copas densas
        box(-60,-.4f,-60,S+120,.1f,S+120,.13f,.27f,.12f);
        for(int k=0;k<28;k++){float x=noise(k,21)*(S+40)-20,z=noise(k,22)*(S+40)-20,h=8+noise(k,23)*10;limb({x,0,z},{x,h,z},.38f,.25f,{.30f,.20f,.12f},8);ball({x,h,z},2.1f+noise(k,24)*1.5f,{.10f,.32f,.12f});ball({x+1,h-.5f,z+.7f},1.6f,{.14f,.40f,.15f});}
    } else if (mapId == 9) { // AEROPORTO: pistas, hangares e luzes de balizamento
        box(-60,-.4f,-60,S+120,.1f,S+120,.32f,.34f,.36f);
        box(-20,.01f,S*.5f, S+40,.025f,8,.12f,.13f,.14f);
        for(float z=4;z<S;z+=7)box(S*.5f,.035f,z, .22f,.025f,3,.92f,.92f,.84f);
        for(float x:{-12.f,S+12.f}){box(x,3,S*.5f,12,6,20,.52f,.55f,.58f);box(x,6,S*.5f,13,.35f,21,.72f,.74f,.76f);}
        for(float z:{8.f,18.f,28.f,38.f,48.f})for(float x:{-5.f,S+5.f})ball({x,.18f,z},.16f,{.95f,.72f,.18f});
    } else if (mapId == 0) {
        box(-60, -.4f, -60, S + 120, .1f, S + 120, .5f, .42f, .3f);
        for (int k = 0; k < 16; k++) {   // casas e telhados ao fundo
            float a = k * .3927f, x = S / 2 + std::cos(a) * 46, z = S / 2 + std::sin(a) * 46, h = 5 + noise(k, 3) * 5;
            box(x - 4, 0, z - 4, 8, h, 8, .7f + noise(k, 1) * .2f, .55f, .4f);
            limb({x, h, z}, {x, h + 3, z}, 6.2f, .1f, {.6f,.25f,.15f}, 4);
        }
        for (float z : {S * .27f, S * .5f, S * .73f}) {   // bandeirinhas
            box(0, 4.9f, z, S, .02f, .02f, .2f, .2f, .2f);
            for (int k = 0; k < 60; k++) box(k + .2f, 4.55f, z, .35f, .35f, .02f, k % 3 == 0, k % 3 == 1 ? .8f : .15f, k % 3 == 2 ? .9f : .1f);
        }
    } else if (mapId == 1) {
        box(-90, -1.2f, -90, S + 180, .2f, S + 180, .08f, .3f, .45f);   // mar
        box(S + 9, -1, 8, 12, 5, 38, .12f, .13f, .16f); box(S + 9, 4, 8, 12, .8f, 38, .65f, .12f, .1f);   // navio
        box(S + 12, 4.8f, 36, 7, 6, 8, .9f, .9f, .88f); limb({S + 15.5f, 10.8f, 40}, {S + 15.5f, 14, 40}, 1.1f, 1, {.8f,.15f,.1f});
        for (float z : {10.f, 42.f}) {   // guindastes
            for (float x : {-14.f, -8.f}) box(x, -1, z, .8f, 19, .8f, .95f, .7f, .05f);
            box(-15, 18, z - .2f, 30, 1.2f, 1.2f, .95f, .7f, .05f); box(-12, 16, z - .5f, 3, 2, 2, .25f, .27f, .3f);
            box(9, 10, z + .35f, .1f, 8, .1f, .15f, .15f, .15f); box(7.5f, 8, z - .6f, 3, 2, 2, .7f, .2f, .15f);
        }
    } else if (mapId == 2) {
        box(-60, -.4f, -60, S + 120, .1f, S + 120, .33f, .36f, .28f);
        for (float x : {-18.f, S + 18}) for (float z : {14.f, 46.f}) {   // torres de resfriamento com vapor
            limb({x, 0, z}, {x, 13, z}, 9, 5.2f, {.66f,.66f,.64f}, 18); limb({x, 13, z}, {x, 20, z}, 5.2f, 6.4f, {.66f,.66f,.64f}, 18);
        }
        for (float x : {18.f, 42.f}) {   // chamines
            limb({x, 0, -14}, {x, 26, -14}, 1.8f, 1.2f, {.6f,.3f,.22f}, 12);
            for (float y : {18.f, 23.f}) limb({x, y, -14}, {x, y + 1.5f, -14}, 1.6f, 1.55f, {.92f,.92f,.9f}, 12);
        }
        for (float x = 0; x <= S; x += 12) { box(x, 0, S + 8, .5f, 12, .5f, .35f, .37f, .4f); box(x - 2, 11, S + 8, 4.5f, .3f, .3f, .35f, .37f, .4f); box(x, 11.3f, S + 8, 12, .05f, .05f, .1f, .1f, .1f); }
    } else {
        box(-70, -.5f, -70, S + 140, .12f, S + 140, .48f, .43f, .34f);
        for (int k = 0; k < 12; ++k) {
            float a = k * .5236f, x = S * .5f + std::cos(a) * 43.f, z = S * .5f + std::sin(a) * 43.f;
            float h = 5.f + noise(k, 8) * 8.f;
            box(x, h * .5f, z, 9.f + noise(k, 3) * 5.f, h, 8.f + noise(k, 4) * 6.f, .43f + noise(k, 2) * .12f, .39f + noise(k, 5) * .10f, .30f + noise(k, 7) * .08f);
        }
        for (float x : {-12.f, S + 12.f}) {
            box(x, 8, S * .5f, .8f, 16, .8f, .22f, .23f, .24f);
            box(x + 5, 15.5f, S * .5f, 11.f, .55f, .55f, .9f, .58f, .12f);
            limb({x + 9, 15.2f, S * .5f}, {x + 9, 5.f, S * .5f}, .12f, .12f, {.2f,.21f,.22f});
        }
        for (int k = 0; k < 18; ++k) {
            float x = noise(k, 11) * S, z = noise(k, 13) * S;
            ball({x, .35f, z}, .35f + noise(k, 17) * .8f, {.48f,.45f,.39f});
        }
    }
}
static void sceneryAnim() {   // partes que se mexem
    const float S = MS * CELL, time = (float)GetTime();
    if (mapId == 1) for (int k = 0; k < 40; k++) { float x = -40 + noise(k, 2) * (S + 80), z = -25 - noise(k, 5) * 30, w = std::sin(time + k); box(x + w, -.97f, k % 2 ? z : S - z, 3, .02f, .25f, .5f, .7f, .8f); }
    if (mapId == 2) for (float x : {-18.f, S + 18}) for (float z : {14.f, 46.f})
        for (int k = 0; k < 5; k++) { float t = std::fmod(time * .12f + k * .2f, 1.f); ball({x + t * 5, 21 + t * 10, z}, 3 + t * 2.5f, {.8f,.8f,.82f}); }
}
static void drawSky() {   // nuvens de dia e estrelas a noite
    const float keep = fogEnd, r = dayR, g = dayG, b = dayB, t = (float)GetTime(), mid = MS * CELL / 2;
    fogEnd = 0;
    if (cfg.timeOfDay == 2) {
        dayR = dayG = dayB = 1;
        for (int i = 0; i < (sv.quality >= 3 ? 90 : sv.quality >= 1 ? 55 : 24); i++) {
            const float a = noise(i, 3) * 6.283f + i, e = .18f + noise(i, 7) * 1.1f;
            box(camX + std::cos(a) * std::cos(e) * 90, std::sin(e) * 90, camZ + std::sin(a) * std::cos(e) * 90, .28f, .28f, .28f, .9f, .92f, 1);
        }
    } else for (int i = 0; i < (sv.quality >= 3 ? 10 : 6); i++) {
        const float x = std::fmod(noise(i, 1) * 220 + t * .8f, 220.f) - 110 + mid, z = noise(i, 2) * 180 - 90 + mid, y = 34 + noise(i, 5) * 10;
        box(x, y, z, 11, 1.2f, 6, .95f, .96f, .98f); box(x + 3, y + .9f, z + 1, 6, 1.4f, 4, .98f, .98f, 1);
    }
    fogEnd = keep; dayR = r; dayG = g; dayB = b;
}
static void drawCell(int i, int j, bool fine) {
        char t = MAPS[mapId][j][i];
        float x = i * CELL, z = j * CELL;
        const bool themed = (mapId >= 4 && mapId <= 7) || mapId == 9 || mapId == 10;
        if (themed) {
            if (t != '#') floorCell(i, j, fine);
            if (t == 'c') propCover(i, j, fine);
            if (t == 'K') propCar(x, z, i, j, fine);
            if (t == 'A') propBig(i, j, fine);
            if (t != '#') return;
            roofCell(i, j, fine);
        } else {
        if (t != '#') {   // chao
            float n = noise(i, j) * .05f;
            if (mapId == 0) { box(x, -.2f, z, CELL, .2f, CELL, .4f, .32f, .25f);
                if (fine) for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) { float k = noise(i * 4 + a, j * 4 + b) * .14f; box(x + a * .75f + .04f + (b % 2) * .08f, 0, z + b * .75f + .04f, .64f, .012f, .67f, .48f + k, .42f + k, .34f + k); } }
            if (mapId == 1) { box(x, -.2f, z, CELL, .2f, CELL, .3f + n, .31f + n, .33f + n);
                if (fine) { if (i % 4 == 2) box(x + 1.4f, 0, z + .3f, .18f, .012f, 2.3f, .95f, .75f, .1f);
                    for (int a = 0; a < 5; a++) box(x + noise(i + a, j) * 2.7f, 0, z + noise(i, j + a) * 2.7f, .25f, .008f, .2f, .22f, .23f, .25f); } }
            if (mapId == 2) { box(x, -.2f, z, CELL, .2f, CELL, .42f + n, .43f + n, .42f + n);
                if (fine) { box(x, 0, z, CELL, .01f, .05f, .25f, .25f, .25f); box(x, 0, z, .05f, .01f, CELL, .25f, .25f, .25f);
                    if (noise(i, j) < .18f) for (int k = 0; k < 9; k++) box(x + .4f, .004f, z + .5f + k * .22f, 2.2f, .012f, .08f, .18f, .19f, .2f); } }
            if (mapId == 3 || mapId == 8) { box(x, -.2f, z, CELL, .2f, CELL, .48f + n, .43f + n, .34f + n);
                if (fine) { for (int k = 0; k < 5; ++k) box(x + .25f + k * .52f, .006f, z + .35f + noise(i + k, j) * 1.9f, .24f, .012f, .18f, .34f, .31f, .27f);
                    if (noise(i + 7, j + 3) < .22f) ball({x + 1.45f, .12f, z + 1.2f}, .16f, {.52f,.48f,.40f}); } }
        }
        if (t == 'c') crateCell(i, j, fine);
        if (t != '#') return;
        if (mapId == 0) box(x, 3.98f, z, CELL, .06f, CELL, .62f, .3f, .2f); else box(x, 3.98f, z, CELL, .06f, CELL, .34f, .35f, .37f);
        }
        for (int dir = 0; dir < 4; dir++) {   // so as faces visiveis
            int ni = i + (dir == 0) - (dir == 1), nj = j + (dir == 2) - (dir == 3);
            bool edge = ni < 0 || nj < 0 || ni >= MS || nj >= MS;
            if (!edge && MAPS[mapId][nj][ni] == '#') {   // andar de cima aparece se o vizinho for mais baixo
                if (extraHeight(i, j) <= extraHeight(ni, nj)) continue;
            }
            bool near3 = fine && !edge;
            if (mapId == 4) cidadeWall(i, j, dir, near3); else if (mapId == 5) baseWall(i, j, dir, near3); else if (mapId == 6) fabricaWall(i, j, dir, near3);
            else if (mapId == 7) condoWall(i, j, dir, near3); else if (mapId == 9) aeroWall(i, j, dir, near3); else if (mapId == 10) favelaWall(i, j, dir, near3);
            else if (mapId == 0) feiraWall(i, j, dir, near3); else if (mapId == 1) portoWall(i, j, dir, near3); else if (mapId == 2) usinaWall(i, j, dir, near3); else pedreiraWall(i, j, dir, near3);
        }
}
static const int WCHUNK = 4, NCH = (MS + WCHUNK - 1) / WCHUNK;
static GeoCache chunkGeo[NCH][NCH][2], sceneGeo;
static int bakedMap = -1, bakedQuality = -1;
// ===================== BATTLE ROYALE: DESENHO =====================
const int BR_NC = 16; const float BR_CH = BR_WS / BR_NC;
static GeoCache brGeo[BR_NC][BR_NC][2], brSeaGeo;
static std::vector<int> brCB[BR_NC][BR_NC], brCD[BR_NC][BR_NC];
static bool brIndexed = false;
static Texture2D brMapTex = {};
static int brChunkOf(float v) { return std::max(0, std::min(BR_NC - 1, (int)(v / BR_CH))); }
static void brQ(Vector3 a, Vector3 b, Vector3 c, Vector3 d, BRGB col, float k = 1) {
    rlBegin(RL_QUADS); rlColor4f(col.r * k * dayR, col.g * k * dayG, col.b * k * dayB, 1);
    rlVertex3f(a.x, a.y, a.z); rlVertex3f(b.x, b.y, b.z); rlVertex3f(c.x, c.y, c.z); rlVertex3f(d.x, d.y, d.z); rlEnd();
}
static void brCone(float x, float y, float z, float r0, float r1, float h, int seg, BRGB c) {
    for (int i = 0; i < seg; i++) {
        const float a = i * 6.2831853f / seg, b = (i + 1) * 6.2831853f / seg, k = .72f + .28f * std::cos(a - .9f);
        brQ({x + std::cos(a) * r0, y, z + std::sin(a) * r0}, {x + std::cos(b) * r0, y, z + std::sin(b) * r0}, {x + std::cos(b) * r1, y + h, z + std::sin(b) * r1}, {x + std::cos(a) * r1, y + h, z + std::sin(a) * r1}, c, k);
        if (r1 > .05f) brQ({x, y + h, z}, {x + std::cos(a) * r1, y + h, z + std::sin(a) * r1}, {x + std::cos(b) * r1, y + h, z + std::sin(b) * r1}, {x, y + h, z}, c, 1.05f);
    }
}
static BRGB brGroundColor(float x, float z, float h) {
    const float n = brHash((int)(x / BR_STEP), (int)(z / BR_STEP)) * .06f - .03f, big = brNoise(x / 60, z / 60);
    BRGB c = {.27f + big * .12f + n, .46f + big * .08f + n, .17f + n};                       // grama
    if (h < 1.3f) c = {.82f + n, .74f + n, .52f + n};                                          // areia
    if (h < -.3f) c = {.45f, .46f, .34f};
    const float slope = std::fabs(brTerrain(x + 4, z) - brTerrain(x - 4, z)) + std::fabs(brTerrain(x, z + 4) - brTerrain(x, z - 4));
    if (slope > 6.f) c = {.46f + n, .41f + n, .33f + n};
    if (std::hypot(x - 1000, z - 1000) < 205) c = {.42f + n, .42f + n, .43f + n};              // calcada da cidade
    if (std::hypot(x - 1430, z - 600) < 222) c = {.52f + n * 2, .45f + n, .37f + n};           // chao da favela
    if (x > 302 && x < 558 && z > 302 && z < 558) c = {.55f + n * 2, .49f + n * 2, .34f + n};  // terra batida da base
    if (x > 140 && x < 640 && z > 1300 && z < 1570) c = {.5f + n, .52f + n, .5f + n};
    if (x > 1400 && x < 1690 && z > 1330 && z < 1590) c = {.48f + n, .47f + n, .46f + n};
    if (x > 888 && x < 1112 && z > 1718 && z < 1822) c = {.44f + n, .44f + n, .46f + n};
    if (x > 1520 && x < 1750 && z > 930 && z < 1160) c = {.3f + n, .6f + n, .24f + n};
    if (x > 880 && x < 1140 && z > 180 && z < 420) c = ((int)(x / 12) % 2) ? BRGB{.62f + n, .5f + n, .24f} : BRGB{.4f + n, .56f + n, .2f};
    return c;
}
static void brTerrainChunk(int ci, int cj, int step) {
    const int n = (int)(BR_CH / BR_STEP);   // 25 quadrados de 5 m
    for (int j = 0; j < n; j += step) for (int i = 0; i < n; i += step) {
        const float x0 = ci * BR_CH + i * BR_STEP, z0 = cj * BR_CH + j * BR_STEP, x1 = x0 + step * BR_STEP, z1 = z0 + step * BR_STEP;
        const float a = brTerrain(x0, z0), b = brTerrain(x0, std::min(z1, BR_WS - .01f)), c = brTerrain(std::min(x1, BR_WS - .01f), std::min(z1, BR_WS - .01f)), d = brTerrain(std::min(x1, BR_WS - .01f), z0);
        const float light = std::max(.62f, std::min(1.18f, .95f + (a - c) * .035f / step + (b - d) * .012f / step));
        const float mx = (x0 + x1) / 2, mz = (z0 + z1) / 2;
        brQ({x0, a, z0}, {x0, b, z1}, {x1, c, z1}, {x1, d, z0}, brGroundColor(mx, mz, (a + b + c + d) / 4), light);
    }
    bool wet = false;
    for (float x = 0; x <= BR_CH; x += 12.5f) for (float z = 0; z <= BR_CH; z += 12.5f) if (brTerrain(ci * BR_CH + x, cj * BR_CH + z) < 0) wet = true;
    if (wet) { const float x0 = ci * BR_CH, z0 = cj * BR_CH; brQ({x0, -.05f, z0}, {x0, -.05f, z0 + BR_CH}, {x0 + BR_CH, -.05f, z0 + BR_CH}, {x0 + BR_CH, -.05f, z0}, {.1f, .38f, .52f}); }
}
static void brRoadsChunk(int ci, int cj, bool fine) {
    const float ds = fine ? 2.5f : 12.f, lift = fine ? .12f : .55f;
    for (const auto& r : BR_ROADS) {
        const float len = std::hypot(r[2] - r[0], r[3] - r[1]); if (len < 1) continue;
        const float ux = (r[2] - r[0]) / len, uz = (r[3] - r[1]) / len, nx = -uz, nz = ux;
        for (float s = 0; s < len; s += ds) {
            const float e = std::min(len, s + ds), ax = r[0] + ux * s, az = r[1] + uz * s, bx = r[0] + ux * e, bz = r[1] + uz * e;
            if (brChunkOf(ax) != ci || brChunkOf(az) != cj) continue;
            if (std::fabs(ax - brRiverX(az)) < 34) continue;   // ali e a ponte
            auto v = [&](float x, float z, float o, float up) { return Vector3{x + nx * o, brTerrain(x + nx * o, z + nz * o) + up, z + nz * o}; };
            for (float o = -4; o < 4; o += 4) brQ(v(ax, az, o, lift), v(ax, az, o + 4, lift), v(bx, bz, o + 4, lift), v(bx, bz, o, lift), {.2f, .2f, .22f});
            if (fine && (int)(s / ds) % 3 != 0) brQ(v(ax, az, -.12f, lift + .03f), v(ax, az, .12f, lift + .03f), v(bx, bz, .12f, lift + .03f), v(bx, bz, -.12f, lift + .03f), {.95f, .8f, .2f});
        }
    }
}
// detalhe numa face da caixa: f 0=+z 1=-z 2=+x 3=-x; u ao longo da face
static void brFaceQ(const BBox& b, int f, float u0, float u1, float y0, float y1, BRGB c, float out = .03f) {
    if (f == 0) brQ({b.x0 + u0, y0, b.z1 + out}, {b.x0 + u1, y0, b.z1 + out}, {b.x0 + u1, y1, b.z1 + out}, {b.x0 + u0, y1, b.z1 + out}, c);
    if (f == 1) brQ({b.x0 + u0, y0, b.z0 - out}, {b.x0 + u1, y0, b.z0 - out}, {b.x0 + u1, y1, b.z0 - out}, {b.x0 + u0, y1, b.z0 - out}, c);
    if (f == 2) brQ({b.x1 + out, y0, b.z0 + u0}, {b.x1 + out, y0, b.z0 + u1}, {b.x1 + out, y1, b.z0 + u1}, {b.x1 + out, y1, b.z0 + u0}, c);
    if (f == 3) brQ({b.x0 - out, y0, b.z0 + u0}, {b.x0 - out, y0, b.z0 + u1}, {b.x0 - out, y1, b.z0 + u1}, {b.x0 - out, y1, b.z0 + u0}, c);
}
static void brDrawBox(const BBox& b, bool fine) {
    if (b.kind == BK_HIDDEN) return;
    const BRGB c = b.c;
    const Vector3 A = {b.x0, b.y0, b.z0}, B = {b.x1, b.y0, b.z0}, C = {b.x1, b.y0, b.z1}, D = {b.x0, b.y0, b.z1}, E = {b.x0, b.y1, b.z0}, F = {b.x1, b.y1, b.z0}, G = {b.x1, b.y1, b.z1}, H = {b.x0, b.y1, b.z1};
    brQ(E, H, G, F, b.kind == BK_FAVELA || b.kind == BK_CITY || b.kind == BK_GLASS ? BRGB{.58f, .56f, .53f} : c, 1.f);   // topo (laje)
    brQ(D, C, G, H, c, .86f); brQ(A, E, F, B, c, .72f); brQ(B, F, G, C, c, .64f); brQ(A, D, H, E, c, .78f);
    if (fine && b.y0 > brTerrain((b.x0 + b.x1) / 2, (b.z0 + b.z1) / 2) + 1.2f) brQ(A, B, C, D, c, .5f);
    const float wx = b.x1 - b.x0, wz = b.z1 - b.z0, hgt = b.y1 - b.y0;
    if (b.kind == BK_CITY || b.kind == BK_GLASS) {
        const BRGB glass = b.kind == BK_GLASS ? BRGB{.3f, .55f, .72f} : BRGB{.17f, .26f, .36f};
        for (int f = 0; f < 4; f++) {
            const float w = f < 2 ? wx : wz;
            for (float y = b.y0 + 2.2f; y + 1.6f < b.y1; y += 3.2f) {
                if (!fine) { brFaceQ(b, f, .8f, w - .8f, y, y + 1.6f, glass, .06f); continue; }
                if (b.kind == BK_GLASS) { brFaceQ(b, f, .3f, w - .3f, y - .9f, y + 1.9f, glass); for (float u = 2; u < w - 1; u += 2.5f) brFaceQ(b, f, u, u + .12f, y - .9f, y + 1.9f, {.8f, .84f, .88f}, .05f); }
                else for (float u = 1.f; u + 1.6f < w; u += 3.f) { brFaceQ(b, f, u, u + 1.7f, y, y + 1.6f, {.86f, .86f, .84f}, .025f); brFaceQ(b, f, u + .12f, u + 1.58f, y + .12f, y + 1.48f, brHash((int)(u * 7 + b.x0), (int)(y * 3 + f)) < .2f ? BRGB{.95f, .85f, .5f} : glass, .05f); }
            }
        }
    } else if (b.kind == BK_FAVELA) {
        const int seed = (int)(b.x0 * 13 + b.z0 * 7);
        for (int f = 0; f < 4; f++) {
            const float w = f < 2 ? wx : wz; int k = 0;
            for (float y = b.y1 - 1.9f; y > b.y0 + .6f && k < 4; y -= 2.8f, k++) {
                const float u = .7f + brHash(seed + f, k) * std::max(0.f, w - 2.6f);
                brFaceQ(b, f, u, u + 1.3f, y, y + 1.1f, {.12f, .15f, .2f}, .05f);
                if (fine) { brFaceQ(b, f, u - .12f, u + 1.42f, y - .12f, y + 1.22f, {.9f, .9f, .86f}, .03f); brFaceQ(b, f, u + .62f, u + .7f, y, y + 1.1f, {.9f, .9f, .86f}, .07f);
                    brFaceQ(b, f, 0, w, y + 1.55f, y + 1.72f, brShade(c, .62f)); }
            }
            if (fine && brHash(seed, f) < .45f) { const float u = .4f + brHash(seed, f + 5) * std::max(0.f, w - 1.8f), y = b.y1 - 2.8f; brFaceQ(b, f, u, u + 1.f, std::max(b.y0, y), std::max(b.y0, y) + 2.1f, {.35f, .22f, .13f}, .06f); }
            if (fine) for (float y = b.y0 + .9f; y < b.y1 - .3f; y += .55f) if (seed % 3 == 0) brFaceQ(b, f, 0, w, y, y + .045f, brShade(c, .72f), .015f);   // tijolo aparente
        }
    } else if (b.kind == BK_METAL && fine) {
        for (int f = 0; f < 4; f++) { const float w = f < 2 ? wx : wz; for (float u = .3f; u < w - .2f; u += .7f) brFaceQ(b, f, u, u + .2f, b.y0 + .15f, b.y1 - .15f, brShade(c, .74f)); }
    } else if (b.kind == BK_HOUSE && fine && hgt > 2) {
        const bool along = wx > wz; for (int f = along ? 0 : 2; f < (along ? 2 : 4); f++) brFaceQ(b, f, 0, along ? wx : wz, b.y0, b.y0 + .3f, brShade(c, .65f), .02f);
    }
}
static void brDrawDeco(const BDeco& d, bool fine) {
    switch (d.type) {
    case BD_BOX: case BD_GLASS: {
        if (!fine && d.a * d.c < 6 && d.b < 3) return;
        BBox b = {d.x, d.y, d.z, d.x + d.a, d.y + d.b, d.z + d.c, d.col, BK_PLAIN}; brDrawBox(b, false); break; }
    case BD_TANK: brCone(d.x, d.y, d.z, d.a, d.a * 1.05f, d.b, fine ? 10 : 5, d.col); if (fine) brCone(d.x, d.y + d.b, d.z, d.a * 1.1f, d.a * .4f, .18f, 10, {.2f, .5f, .95f}); break;
    case BD_CYL: brCone(d.x, d.y, d.z, d.a, d.a * (d.a > 1 && d.b > 20 ? .75f : 1.f), d.b, fine ? 14 : 7, d.col); break;
    case BD_ROOF: {   // telhado de duas aguas
        const float x0 = d.x, x1 = d.x + d.a, z0 = d.z, z1 = d.z + d.c, mz = d.z + d.c / 2, y = d.y, top = d.y + d.b;
        brQ({x0, y, z0}, {x0, top, mz}, {x1, top, mz}, {x1, y, z0}, d.col, .82f); brQ({x0, y, z1}, {x1, y, z1}, {x1, top, mz}, {x0, top, mz}, d.col, 1.f);
        brQ({x0, y, z0}, {x0, y, z1}, {x0, top, mz}, {x0, top, mz}, d.col, .6f); brQ({x1, y, z0}, {x1, top, mz}, {x1, top, mz}, {x1, y, z1}, d.col, .6f);
        if (fine) for (float t = .2f; t < .95f; t += .2f) for (float s : {0.f, 1.f}) { const float z = s ? z1 + (mz - z1) * t : z0 + (mz - z0) * t, yy = y + d.b * t + .03f; brQ({x0, yy, z - .06f}, {x0, yy, z + .06f}, {x1, yy, z + .06f}, {x1, yy, z - .06f}, d.col, .6f); }
        break; }
    case BD_TREE: {
        const float h = d.a; const BRGB leaf = {.12f + d.b * .12f, .34f + d.b * .14f, .13f};
        brCone(d.x, d.y - .3f, d.z, .28f, .18f, h * .5f, fine ? 6 : 3, d.col);
        if (!fine) { brCone(d.x, d.y + h * .3f, d.z, h * .3f, 0, h * .75f, 4, leaf); break; }
        if (d.b < .5f) for (int k = 0; k < 3; k++) brCone(d.x, d.y + h * (.3f + k * .22f), d.z, h * (.34f - k * .08f), 0, h * .38f, 9, brShade(leaf, 1 + k * .12f));   // pinheiro
        else for (int k = 0; k < 4; k++) { const float a = k * 1.9f + d.b * 9, ox = k ? std::cos(a) * h * .16f : 0, oz = k ? std::sin(a) * h * .16f : 0, r = h * (k ? .17f : .24f), yy = d.y + h * (k ? .55f : .72f);
            brCone(d.x + ox, yy - r * .8f, d.z + oz, r * .55f, r, r * .8f, 8, brShade(leaf, .9f)); brCone(d.x + ox, yy, d.z + oz, r, r * .2f, r * .85f, 8, brShade(leaf, 1.15f + k * .04f)); }
        break; }
    case BD_PALM: {
        brCone(d.x, d.y - .3f, d.z, .25f, .17f, d.a, fine ? 7 : 3, {.5f, .38f, .22f});
        for (int k = 0; k < (fine ? 7 : 4); k++) { const float a = k * (fine ? .897f : 1.57f), ux = std::cos(a), uz = std::sin(a), y = d.y + d.a;
            brQ({d.x, y, d.z}, {d.x + ux * 1.5f - uz * .5f, y + .25f, d.z + uz * 1.5f + ux * .5f}, {d.x + ux * 3.1f, y - .8f, d.z + uz * 3.1f}, {d.x + ux * 1.5f + uz * .5f, y + .25f, d.z + uz * 1.5f - ux * .5f}, {.14f, .5f, .16f}); }
        break; }
    case BD_BUSH: if (fine) { brCone(d.x, d.y, d.z, d.a * .7f, d.a, d.a * .6f, 7, d.col); brCone(d.x, d.y + d.a * .6f, d.z, d.a, d.a * .2f, d.a * .6f, 7, brShade(d.col, 1.2f)); } break;
    case BD_ROCK: brCone(d.x, d.y - .4f, d.z, d.a * 1.35f, d.a * .9f, d.a * .7f + .4f, fine ? 7 : 4, d.col); brCone(d.x + d.a * .1f, d.y + d.a * .7f, d.z, d.a * .9f, d.a * .25f, d.a * .45f, fine ? 7 : 4, brShade(d.col, 1.12f)); break;
    case BD_WIRE: if (fine) { if (d.b > .5f) brQ({d.x - d.a, d.y + .6f, d.z}, {d.x, d.y, d.z}, {d.x, d.y + .05f, d.z}, {d.x - d.a, d.y + .65f, d.z}, d.col), brQ({d.x, d.y, d.z}, {d.x + d.a, d.y + .9f, d.z}, {d.x + d.a, d.y + .95f, d.z}, {d.x, d.y + .05f, d.z}, d.col);
            else brQ({d.x, d.y + .8f, d.z - d.a}, {d.x, d.y, d.z}, {d.x, d.y + .05f, d.z}, {d.x, d.y + .85f, d.z - d.a}, d.col), brQ({d.x, d.y, d.z}, {d.x, d.y + .4f, d.z + d.a}, {d.x, d.y + .45f, d.z + d.a}, {d.x, d.y + .05f, d.z}, d.col); }
        break;
    case BD_PLANE: {   // aviao de passageiros estacionado (a = escala, b = direcao)
        rlPushMatrix(); rlTranslatef(d.x, d.y, d.z); rlRotatef(d.b * 57.2958f, 0, 1, 0);
        const Col white = {d.col.r, d.col.g, d.col.b}, blue = {.1f, .25f, .7f}, gray = {.5f, .52f, .55f};
        const float keep = lodF; lodF = fine ? .8f : .35f;
        limb({0, 2.6f, -10}, {0, 2.6f, 9}, 1.7f, 1.7f, white, 14); limb({0, 2.6f, 9}, {0, 2.4f, 12.5f}, 1.7f, .4f, white, 14); limb({0, 2.6f, -10}, {0, 3.2f, -15}, 1.7f, .35f, white, 14);
        limb({0, 2.2f, 1}, {-12, 2.4f, -3}, .5f, .18f, gray, 6); limb({0, 2.2f, 1}, {12, 2.4f, -3}, .5f, .18f, gray, 6);
        limb({0, 3.5f, -12}, {0, 8, -15}, .6f, .2f, blue, 6); limb({0, 3, -13}, {-4.5f, 3.2f, -15}, .3f, .1f, gray, 6); limb({0, 3, -13}, {4.5f, 3.2f, -15}, .3f, .1f, gray, 6);
        for (float x : {-5.f, 5.f}) { limb({x, 1.5f, -1}, {x, 1.5f, 2}, .75f, .7f, gray, 10); limb({x * .25f, 1.6f, 0}, {x * .25f, .4f, 0}, .18f, .18f, gray, 6); }
        limb({0, 1.2f, 8}, {0, .4f, 8}, .16f, .16f, gray, 6);
        box(-1.68f, 2.8f, -8, 3.36f, .35f, 16, blue.r, blue.g, blue.b);
        lodF = keep; rlPopMatrix(); break; }
    }
}
static void brBuildIndex() {
    if (brIndexed) return;
    brIndexed = true;
    for (size_t i = 0; i < brBoxes.size(); i++) brCB[brChunkOf((brBoxes[i].z0 + brBoxes[i].z1) / 2)][brChunkOf((brBoxes[i].x0 + brBoxes[i].x1) / 2)].push_back((int)i);
    for (size_t i = 0; i < brDecos.size(); i++) brCD[brChunkOf(brDecos[i].z)][brChunkOf(brDecos[i].x)].push_back((int)i);
    // mapa de cima (minimapa)
    const int S = 512; Image img = GenImageColor(S, S, Color{26, 80, 110, 255});
    for (int y = 0; y < S; y++) for (int x = 0; x < S; x++) {
        const float wx = (x + .5f) * BR_WS / S, wz = (y + .5f) * BR_WS / S, h = brTerrain(wx, wz);
        if (h < 0) continue;
        BRGB c = brGroundColor(wx, wz, h); float k = std::max(.7f, std::min(1.2f, 1 + (brTerrain(wx - 6, wz - 6) - brTerrain(wx + 6, wz + 6)) * -.025f));
        if (brRoadDist(wx, wz) < 5) c = {.82f, .78f, .62f}, k = 1;
        ImageDrawPixel(&img, x, y, Color{(unsigned char)std::min(255.f, c.r * k * 255), (unsigned char)std::min(255.f, c.g * k * 255), (unsigned char)std::min(255.f, c.b * k * 255), 255});
    }
    for (const auto& b : brBoxes) if (b.kind != BK_HIDDEN && b.y1 - b.y0 > 1.5f) {
        const int x0 = (int)(b.x0 * S / BR_WS), y0 = (int)(b.z0 * S / BR_WS);
        ImageDrawRectangle(&img, x0, y0, std::max(1, (int)((b.x1 - b.x0) * S / BR_WS)), std::max(1, (int)((b.z1 - b.z0) * S / BR_WS)),
            Color{(unsigned char)(b.c.r * 190), (unsigned char)(b.c.g * 190), (unsigned char)(b.c.b * 190), 255});
    }
    for (const auto& d : brDecos) if (d.type == BD_TREE) ImageDrawPixel(&img, (int)(d.x * S / BR_WS), (int)(d.z * S / BR_WS), Color{34, 84, 40, 255});
    brMapTex = LoadTextureFromImage(img); UnloadImage(img);
}
static void brChunk(int ci, int cj, bool fine) {
    brTerrainChunk(ci, cj, fine ? 1 : 5);
    brRoadsChunk(ci, cj, fine);
    for (int i : brCB[cj][ci]) { const BBox& b = brBoxes[i]; if (!fine && std::max(b.x1 - b.x0, b.z1 - b.z0) < 3 && b.y1 - b.y0 < 4) continue; brDrawBox(b, fine); }
    for (int i : brCD[cj][ci]) brDrawDeco(brDecos[i], fine);
}
static float brViewDist() { static const float V[4] = {650, 950, 1500, 2600}; return V[std::max(0, std::min(3, sv.quality))]; }
static void brDrawWorld() {
    brBuild(); brBuildIndex();
    const Player& p = m.p[me];
    const bool high = camEY - brTerrain(camX, camZ) > 60;
    const float view = high ? 2800.f : brViewDist(), fe = view * 1.12f, nearD = sv.quality == 0 ? 130.f : sv.quality == 1 ? 170.f : sv.quality == 2 ? 220.f : 280.f;
    (void)p;
    const float r = dayR, g = dayG, b = dayB; const Vector3 day = {r, g, b};
    auto bake = [&](GeoCache& geo, auto&& fn) { rlDrawRenderBatchActive(); geoBeginRecord(); dayR = dayG = dayB = 1; fn(); geoEndRecord(geo); dayR = r; dayG = g; dayB = b; };
    const float fx = std::sin(camYaw), fz = std::cos(camYaw), rad = BR_CH * .75f;
    int budget = 2;   // no maximo 2 blocos detalhados novos por quadro (sem engasgo)
    auto sea = [] { const BRGB w = {.1f, .38f, .52f};
        for (int i = -2; i < 6; i++) for (int j = -2; j < 6; j++) if (i < 0 || j < 0 || i > 3 || j > 3) brQ({i * 500.f, -.05f, j * 500.f}, {i * 500.f, -.05f, j * 500.f + 500}, {i * 500.f + 500, -.05f, j * 500.f + 500}, {i * 500.f + 500, -.05f, j * 500.f}, w); };
    if (geoOk) { if (!brSeaGeo.built) bake(brSeaGeo, sea); geoDraw(brSeaGeo, 0, 0, 1, camX, camZ, fe, day); } else sea();
    for (int cj = 0; cj < BR_NC; cj++) for (int ci = 0; ci < BR_NC; ci++) {
        const float dx = (ci + .5f) * BR_CH - camX, dz = (cj + .5f) * BR_CH - camZ, d = std::hypot(dx, dz);
        const bool visible = !(d - rad > view) && !(camPitch > -.6f && dx * fx + dz * fz < -rad * 1.3f);
        if (geoOk) {
            GeoCache& farG = brGeo[cj][ci][0]; GeoCache& nearG = brGeo[cj][ci][1];
            if (!farG.built) bake(farG, [&] { brChunk(ci, cj, false); });
            if (d > nearD + 320 && nearG.built) geoFree(nearG);
            const bool wantFine = d < nearD && !(high && camEY - brTerrain(camX, camZ) > 160);
            if (wantFine && !nearG.built && (budget > 0 || d < BR_CH)) { bake(nearG, [&] { brChunk(ci, cj, true); }); budget--; }
            if (visible) geoDraw(wantFine && nearG.built ? nearG : farG, 0, 0, 1, camX, camZ, fe, day);
        } else if (visible && d < 420) brChunk(ci, cj, false);
    }
}
static void brFreeGeo() { for (auto& a : brGeo) for (auto& c : a) for (auto& g : c) geoFree(g); geoFree(brSeaGeo); }

// ---------- aviao militar, helicopteros e paraquedas ----------
static void brRotor(float x, float y, float z, float len, float spin, bool flat) {
    for (int k = 0; k < 4; k++) {
        const float a = spin + k * 1.5708f, c = std::cos(a), s = std::sin(a);
        if (flat) limb({x, y, z}, {x + c * len, y, z + s * len}, .16f, .1f, {.08f, .08f, .09f}, 5);
        else limb({x, y, z}, {x + c * len, y + s * len, z}, .11f, .07f, {.08f, .08f, .09f}, 5);
    }
}
static void brDrawCargoPlane(float x, float y, float z, float yaw) {
    const float t = (float)GetTime(); const Col body = {.34f, .38f, .32f}, dark = {.22f, .25f, .21f}, glass = {.35f, .6f, .75f};
    rlPushMatrix(); rlTranslatef(x, y, z); rlRotatef(yaw * 57.2958f, 0, 1, 0);
    limb({0, 0, -9}, {0, 0, 10}, 3.1f, 3.1f, body, 20); limb({0, 0, 10}, {0, -.2f, 14}, 3.1f, 1.9f, body, 20); limb({0, -.2f, 14}, {0, -.5f, 16}, 1.9f, .5f, dark, 20);
    limb({0, 0, -9}, {0, 1.6f, -17}, 3.1f, .9f, body, 20);
    box(-1.5f, 1.3f, 12.9f, 3.f, .8f, .9f, glass.r, glass.g, glass.b);
    for (float s : {-1.f, 1.f}) {
        limb({0, 2.9f, 2}, {s * 22, 2.8f, 1}, 1.f, .4f, body, 8); box(s > 0 ? 3.f : -21.f, 2.75f, -.6f, 18, .25f, 3.f, dark.r, dark.g, dark.b);
        for (float ex : {7.5f, 14.5f}) {
            limb({s * ex, 2.3f, .5f}, {s * ex, 2.3f, 5}, .85f, .7f, dark, 12); ball({s * ex, 2.3f, 5.1f}, .35f, {.75f, .75f, .72f});
            brRotor(s * ex, 2.3f, 5.3f, 2.4f, t * 34 * s + ex, false);
        }
        limb({0, 1.8f, -15.5f}, {s * 8.5f, 1.9f, -17}, .55f, .2f, body, 8);
        limb({s * 2.4f, -1.6f, -3}, {s * 2.4f, -1.9f, 3}, 1.f, 1.f, dark, 12);   // caixa do trem de pouso
        for (int k = 0; k < 6; k++) box(s > 0 ? 3.04f : -3.09f, .4f, -6 + k * 2.8f, .05f, .55f, .7f, glass.r, glass.g, glass.b);
        ball({s * 3.12f, .3f, -7.8f}, .02f, {.9f, .9f, .9f});
    }
    limb({0, 2, -13.5f}, {0, 9.5f, -17.5f}, .9f, .3f, body, 8); box(-.1f, 5, -17.6f, .2f, 4.2f, 2.2f, body.r, body.g, body.b);
    // rampa traseira aberta, por onde a tropa pula
    box(-1.9f, -2.1f, -10.2f, 3.8f, 3.6f, .25f, .05f, .05f, .05f);
    rlPushMatrix(); rlTranslatef(0, -2.1f, -10.2f); rlRotatef(-14, 1, 0, 0); box(-1.9f, -.2f, -5.2f, 3.8f, .2f, 5.2f, .3f, .31f, .29f); rlPopMatrix();
    box(-.4f, 1.6f, -10.25f, .8f, .25f, .1f, .1f, 1.f, .25f);   // luz verde de salto
    rlPopMatrix();
}
static void brDrawHeli(float x, float y, float z, float yaw, int k) {
    const float t = (float)GetTime(); const Col body = {.24f, .28f, .2f}, dark = {.13f, .15f, .12f}, glass = {.3f, .55f, .7f};
    rlPushMatrix(); rlTranslatef(x, y + std::sin(t * 1.7f + k * 2) * .5f, z); rlRotatef(yaw * 57.2958f, 0, 1, 0); rlRotatef(6, 1, 0, 0);
    limb({0, 0, -2.2f}, {0, 0, 2.2f}, 1.45f, 1.45f, body, 16); limb({0, 0, 2.2f}, {0, -.3f, 4.2f}, 1.45f, .55f, body, 16);
    limb({0, .25f, 2.3f}, {0, .1f, 3.9f}, 1.12f, .5f, glass, 16);
    limb({0, .4f, -2.2f}, {0, .8f, -8.4f}, .75f, .22f, body, 10); limb({0, .8f, -8.2f}, {0, 2.6f, -9.2f}, .3f, .15f, body, 6);
    limb({-1.4f, .9f, -7.6f}, {1.4f, .9f, -7.6f}, .1f, .1f, dark, 5);
    brRotor(.32f, 1.6f, -9, 1.3f, t * 40, false);
    limb({0, 1.3f, 0}, {0, 2.25f, 0}, .35f, .2f, dark, 8); brRotor(0, 2.3f, 0, 7.2f, t * 22 + k, true);
    for (float s : {-1.f, 1.f}) {
        limb({s * 1.35f, -2.05f, -2}, {s * 1.35f, -2.05f, 2.4f}, .12f, .12f, dark, 6);
        for (float zz : {-1.f, 1.3f}) limb({s * .9f, -1, zz}, {s * 1.35f, -2.05f, zz}, .1f, .1f, dark, 6);
        box(s > 0 ? 1.4f : -1.46f, -.75f, -1.3f, .06f, 1.5f, 2.2f, .04f, .04f, .04f);   // porta aberta
        for (int i = 0; i < 2; i++) { const float zz = -.7f + i * 1.0f;   // soldados sentados na porta
            limb({s * 1.3f, -.55f, zz}, {s * 1.35f, .25f, zz}, .24f, .22f, {.2f, .24f, .16f}, 8); ball({s * 1.36f, .55f, zz}, .19f, {.18f, .2f, .14f});
            limb({s * 1.3f, -.55f, zz}, {s * 1.9f, -.65f, zz}, .12f, .1f, dark, 6); limb({s * 1.9f, -.65f, zz}, {s * 1.95f, -1.35f, zz}, .1f, .09f, dark, 6); }
    }
    rlPopMatrix();
}
static void brDrawChute(Col team) {   // paraquedas tipo asa, com as cordas presas nos ombros
    const float t = (float)GetTime();
    Vector3 prevA = {}, prevB = {};
    for (int i = 0; i <= 9; i++) {
        const float u = (i - 4.5f) / 4.5f, x = u * 3.4f, y = 5.3f - u * u * 1.25f + std::sin(t * 6 + i) * .025f;
        const Vector3 a = {x, y, .95f}, b = {x, y - .12f, -1.0f};
        if (i) { const BRGB c = i % 3 == 2 ? BRGB{team.r, team.g, team.b} : i % 3 == 0 ? BRGB{.12f, .13f, .14f} : BRGB{.85f, .45f, .1f};
            const Vector3 ma = {(prevA.x + a.x) / 2, (prevA.y + a.y) / 2 + .2f, 0};
            brQ(prevA, a, {a.x, a.y + .28f, 0}, {prevA.x, prevA.y + .28f, 0}, c, 1.f); brQ({prevA.x, prevA.y + .28f, 0}, {a.x, a.y + .28f, 0}, b, prevB, c, .85f);
            brQ(prevA, a, b, prevB, c, .55f); (void)ma; }
        if (i % 2 == 0 || i == 9) for (const Vector3& q : {a, b}) limb(q, {u < 0 ? -.24f : .24f, 1.45f, 0}, .008f, .008f, {.08f, .08f, .08f}, 3);
        prevA = a; prevB = b;
    }
}
static void brDrawDiver(Col team) {   // em queda livre: de barriga para baixo, bracos e pernas abertos
    const Col pants = {.2f, .22f, .18f}, dark = {.1f, .1f, .1f}, skin = {.82f, .6f, .46f};
    const float w = std::sin((float)GetTime() * 14) * .03f;
    limb({0, .9f, -.35f}, {0, .95f, .35f}, .19f, .25f, team, 12);
    box(-.17f, 1.08f, -.3f, .34f, .2f, .55f, .16f, .18f, .13f);   // mochila do paraquedas
    ball({0, 1.02f, .62f}, .14f, team); box(-.09f, .95f, .72f, .18f, .06f, .05f, .3f, .6f, .75f);
    for (float s : {-1.f, 1.f}) {
        limb({s * .24f, .95f, .28f}, {s * .66f, .92f, .34f}, .085f, .065f, team, 8); limb({s * .66f, .92f, .34f}, {s * .72f, .97f + w, .78f}, .065f, .05f, pants, 8); ball({s * .72f, .98f + w, .84f}, .055f, skin);
        limb({s * .12f, .9f, -.36f}, {s * .34f, .86f, -.82f}, .11f, .085f, pants, 8); limb({s * .34f, .86f, -.82f}, {s * .42f, 1.14f - w, -1.12f}, .085f, .065f, pants, 8); ball({s * .43f, 1.18f - w, -1.18f}, .08f, dark);
    }
}
static void brDrawIntroHelis(float t) {
    const float yaw = .785398f, dx = .7071f, dz = .7071f, s = t * 38;
    for (int k = 0; k < 3; k++) {
        const float back = k ? 17.f : 0.f, side = k == 1 ? -15.f : k == 2 ? 15.f : 0.f;
        brDrawHeli(250 + dx * (s - back) + dz * side, 118 - (k ? 3.f : 0.f), 250 + dz * (s - back) - dx * side, yaw, k);
    }
}
static void brDrawLoot() {
    const float t = (float)GetTime();
    static const int plain[NSLOT] = {};
    for (size_t i = 0; i < brLoot.size(); i++) {
        const BLoot& l = brLoot[i]; const float dx = l.x - camX, dz = l.z - camZ, d = std::hypot(dx, dz);
        if (d > 70 || brTaken((int)i) || std::fabs(l.y - camEY) > 40) continue;
        const float y = l.y + .42f + std::sin(t * 2.5f + i) * .05f;
        static const BRGB GLOW[11] = {{1.f,.75f,.2f},{.3f,.65f,1.f},{1.f,.25f,.25f},{.35f,1.f,.4f},{.6f,.7f,.3f},{.8f,.8f,.85f},{1.f,1.f,.6f},{1.f,.5f,.1f},{.3f,1.f,.9f},{.75f,.4f,1.f},{.7f,.5f,.3f}};
        const BRGB glow = GLOW[l.type <= BL_BAG ? l.type : 0];
        brQ({l.x - .45f, l.y + .03f, l.z - .45f}, {l.x - .45f, l.y + .03f, l.z + .45f}, {l.x + .45f, l.y + .03f, l.z + .45f}, {l.x + .45f, l.y + .03f, l.z - .45f}, glow, .7f);
        box(l.x - .015f, l.y, l.z - .015f, .03f, l.type == BL_GUN ? 1.6f : .9f, .03f, glow.r, glow.g, glow.b);
        if (l.type == BL_GUN) {
            if (d < 30) { const float keep = lodF; lodF = .5f; rlPushMatrix(); rlTranslatef(l.x, y, l.z); rlRotatef(t * 45 + i * 30, 0, 1, 0); rlScalef(1.35f, 1.35f, 1.35f); drawGun(l.weapon, plain, 0); rlPopMatrix(); lodF = keep; }
            else box(l.x - .3f, y, l.z - .06f, .6f, .14f, .12f, .12f, .12f, .13f);
        } else if (l.type == BL_PLATE) { box(l.x - .18f, y - .1f, l.z - .05f, .36f, .42f, .1f, .18f, .2f, .24f); box(l.x - .12f, y + .06f, l.z + .05f, .24f, .06f, .02f, .3f, .65f, 1.f); }
        else if (l.type == BL_KIT) { box(l.x - .24f, y - .08f, l.z - .16f, .48f, .3f, .32f, .93f, .93f, .9f); box(l.x - .05f, y + .22f, l.z - .12f, .1f, .02f, .24f, .9f, .1f, .1f); box(l.x - .12f, y + .22f, l.z - .05f, .24f, .02f, .1f, .9f, .1f, .1f); }
        else if (l.type == BL_AMMO) { box(l.x - .22f, y - .1f, l.z - .14f, .44f, .26f, .28f, .28f, .36f, .18f); box(l.x - .23f, y + .02f, l.z - .15f, .46f, .05f, .3f, .9f, .8f, .2f); }
        else if (l.type <= BL_FLASH) { box(l.x - .09f, y - .1f, l.z - .09f, .18f, .26f, .18f, glow.r * .6f, glow.g * .6f, glow.b * .6f); box(l.x - .04f, y + .16f, l.z - .04f, .08f, .07f, .08f, .2f, .2f, .2f); }
        else if (l.type == BL_STIM) { box(l.x - .05f, y - .12f, l.z - .05f, .1f, .34f, .1f, 1.f, .55f, .15f); box(l.x - .012f, y + .22f, l.z - .012f, .025f, .1f, .025f, .8f, .8f, .85f); box(l.x - .09f, y - .15f, l.z - .03f, .18f, .03f, .06f, .9f, .9f, .9f); }
        else if (l.type == BL_REVIVE) { box(l.x - .2f, y - .08f, l.z - .12f, .4f, .3f, .24f, .1f, .5f, .5f); box(l.x - .03f, y - .02f, l.z + .121f, .06f, .2f, .01f, 1, 1, 1); box(l.x - .1f, y + .05f, l.z + .121f, .2f, .06f, .01f, 1, 1, 1); }
        else if (l.type == BL_UAV) { box(l.x - .34f, y + .04f, l.z - .05f, .68f, .04f, .1f, .5f, .5f, .55f); box(l.x - .05f, y - .02f, l.z - .24f, .1f, .1f, .48f, .4f, .4f, .45f); box(l.x - .16f, y + .04f, l.z - .24f, .32f, .03f, .07f, .5f, .5f, .55f); }
        else { box(l.x - .2f, y - .12f, l.z - .12f, .4f, .46f, .24f, .42f, .32f, .2f); box(l.x - .14f, y - .06f, l.z + .12f, .28f, .2f, .07f, .34f, .26f, .16f); }
    }
}
static void brDrawZone() {
    if (m.br.t < BR_INTRO) return;
    rlDrawRenderBatchActive(); rlDisableDepthMask();
    const float pulse = .22f + .05f * std::sin((float)GetTime() * 2);
    const int N = 128;
    for (int i = 0; i < N; i++) {
        const float a = i * 6.2831853f / N, b = (i + 1) * 6.2831853f / N;
        const float x0 = m.br.cx + std::cos(a) * m.br.r, z0 = m.br.cz + std::sin(a) * m.br.r, x1 = m.br.cx + std::cos(b) * m.br.r, z1 = m.br.cz + std::sin(b) * m.br.r;
        rlBegin(RL_QUADS); rlColor4f(.45f, .15f, .9f, pulse + .1f); rlVertex3f(x0, -5, z0); rlVertex3f(x1, -5, z1); rlColor4f(.35f, .85f, .55f, .04f); rlVertex3f(x1, 190, z1); rlVertex3f(x0, 190, z0); rlEnd();
    }
    rlDrawRenderBatchActive(); rlEnableDepthMask();
}
static void brDrawSun() {
    box(camX + 900, camEY + 700, camZ + 500, 55, 55, 55, cfg.timeOfDay == 2 ? .9f : 1.f, cfg.timeOfDay == 2 ? .92f : .95f, cfg.timeOfDay == 2 ? 1.f : .65f);
    for (int i = 0; i < 26; i++) {   // nuvens que voce atravessa caindo
        const float x = noise(i, 3) * 2400 - 200 + std::fmod((float)GetTime() * 2, 200.f), z = noise(i, 9) * 2400 - 200, y = 285 + noise(i, 5) * 60;
        if (std::hypot(x - camX, z - camZ) > 1300) continue;
        for (int k = 0; k < 4; k++) brCone(x + k * 14.f - 20, y + (k % 2) * 3, z + noise(i, k) * 16, 9 + noise(k, i) * 8, 3, 6, 7, {.97f, .98f, 1.f});
    }
}
static void drawWorld() {
    const float fe = sv.quality >= 3 ? 105.f : sv.quality >= 1 ? 82.f : 0.f;
    fogEnd = fe;
    if (!geoOk) {
        if (sv.quality >= 1) { scenery(); sceneryAnim(); drawSky(); }
        for (int j = 0; j < MS; j++) for (int i = 0; i < MS; i++)
            drawCell(i, j, sv.quality >= 2 && std::hypot(i * CELL + 1.5f - camX, j * CELL + 1.5f - camZ) < (sv.quality >= 3 ? 18 : 13));
        return;
    }
    if (bakedMap != mapId || bakedQuality != sv.quality) {
        for (auto& r : chunkGeo) for (auto& c : r) for (auto& g : c) geoFree(g);
        geoFree(sceneGeo); bakedMap = mapId; bakedQuality = sv.quality;
    }
    const float r = dayR, g = dayG, b = dayB;
    const Vector3 day = {r, g, b};
    auto bake = [&](GeoCache& geo, auto&& fn) {   // grava sem neblina nem luz do horario (o shader aplica)
        rlDrawRenderBatchActive(); geoBeginRecord(); fogEnd = 0; dayR = dayG = dayB = 1;
        fn(); geoEndRecord(geo); fogEnd = fe; dayR = r; dayG = g; dayB = b;
    };
    if (sv.quality >= 1) {
        if (!sceneGeo.built) bake(sceneGeo, [] { scenery(); });
        geoDraw(sceneGeo, 0, 0, 1, camX, camZ, fe, day);
        sceneryAnim(); drawSky();
    }
    const float fx = std::sin(camYaw), fz = std::cos(camYaw), farD = sv.quality == 0 ? 48.f : sv.quality == 1 ? 75.f : 105.f;
    const float fineD = sv.quality >= 3 ? 22.f : 17.f, radius = WCHUNK * CELL * .71f;
    for (int cj = 0; cj < NCH; cj++) for (int ci = 0; ci < NCH; ci++) {
        const float dx = (ci + .5f) * WCHUNK * CELL - camX, dz = (cj + .5f) * WCHUNK * CELL - camZ, d = std::hypot(dx, dz);
        if (d - radius > farD || dx * fx + dz * fz < -radius) continue;   // fora de vista
        const int lv = sv.quality >= 2 && d < fineD ? 1 : 0;
        GeoCache& geo = chunkGeo[cj][ci][lv];
        if (!geo.built) bake(geo, [&] {
            for (int j = cj * WCHUNK; j < std::min(MS, (cj + 1) * WCHUNK); j++)
                for (int i = ci * WCHUNK; i < std::min(MS, (ci + 1) * WCHUNK); i++) drawCell(i, j, lv == 1);
        });
        geoDraw(geo, 0, 0, 1, camX, camZ, fe, day);
    }
}
static void drawTracers() {
    for (const auto& t : tracers) {
        float dx = t.bx - t.ax, dz = t.bz - t.az, h = std::hypot(dx, dz); if (h < .01f) continue;
        float sx = -dz / h * .02f, sz = dx / h * .02f;
        rlBegin(RL_QUADS);
        rlColor4f(1, .85f, .25f, 1);
        rlVertex3f(t.ax + sx, t.ay, t.az + sz); rlVertex3f(t.ax - sx, t.ay, t.az - sz); rlVertex3f(t.bx - sx, t.by, t.bz - sz); rlVertex3f(t.bx + sx, t.by, t.bz + sz);
        rlVertex3f(t.ax, t.ay + .02f, t.az); rlVertex3f(t.ax, t.ay - .02f, t.az); rlVertex3f(t.bx, t.by - .02f, t.bz); rlVertex3f(t.bx, t.by + .02f, t.bz);
        rlEnd();
    }
}
static void drawExtras3D() {
    const float t = (float)GetTime();
    for (const auto& n : nades) { const Col c = n.type == 0 ? Col{.22f,.3f,.16f} : n.type == 1 ? Col{.45f,.47f,.5f} : Col{.75f,.75f,.55f}; ball({n.x, n.y, n.z}, .09f, c); }
    for (const auto& s : smokes) {
        const float grow = std::min(1.f, (14 - s.t) * 1.4f) * std::min(1.f, s.t * .6f);
        for (int i = 0; i < (sv.quality == 0 ? 6 : sv.quality == 1 ? 8 : 10); i++) {
            float a = i * 2.4f, r = (i % 4) * .48f, v = .62f + (i % 3) * .05f;
            ball({s.x + std::cos(a) * r, s.y + (i % 5 - 2) * .34f + std::sin(t + i) * .08f, s.z + std::sin(a) * r}, (.75f + (i % 3) * .2f) * grow, {v, v, v + .02f});
        }
    }
    for (const auto& p : parts) box(p.x - p.size / 2, p.y - p.size / 2, p.z - p.size / 2, p.size, p.size, p.size, p.r, p.g, p.b);
    if (cfg.marks) for (const auto& k : marks) box(k.x - .035f, k.y - .035f, k.z - .035f, .07f, .07f, .07f, .06f, .05f, .05f);
    if (m.mode == M_TRAIN || m.mode == M_ARMS) for (int k = 0; k < 4; k++) if (m.picks >> k & 1) {
        const Vector3 o = pickPos(k); const float y = .45f + std::sin(t * 3 + k) * .08f;
        box(o.x - .25f, y, o.z - .25f, .5f, .32f, .5f, k < 2 ? .93f : .15f, k < 2 ? .93f : .35f, k < 2 ? .9f : .8f);
        box(o.x - .05f, y + .32f, o.z - .16f, .1f, .02f, .32f, k < 2 ? .9f : .9f, k < 2 ? .1f : .95f, k < 2 ? .1f : 1.f);
        box(o.x - .16f, y + .32f, o.z - .05f, .32f, .02f, .1f, k < 2 ? .9f : .9f, k < 2 ? .1f : .95f, k < 2 ? .1f : 1.f);
    }
}
static const char* KNIFE_NAME[3] = {"ARCO-IRIS", "FOGO", "GALAXIA"};
static const int KNIFE_PRICE[3] = {500, 1500, 3000};
static Col bladeColor(int skin, float u) {   // u ao longo da lamina; a cor corre sozinha
    const float t = (float)GetTime(), a = u * 5.f - t * 3.f;
    if (skin == 1) { const float k = .5f + .5f * std::sin(a * 1.4f); return {1.f, .15f + .7f * k, .03f}; }
    if (skin == 2) { const float k = .5f + .5f * std::sin(a); return {.2f + .55f * k, .1f + .15f * (1 - k), .75f + .25f * k}; }
    return {.5f + .5f * std::sin(a), .5f + .5f * std::sin(a + 2.094f), .5f + .5f * std::sin(a + 4.189f)};
}
static void drawHeldBlade(const Player& p) {   // faca na mao direita do boneco (coordenadas do boneco)
    if (p.hold < 2 || !p.alive) return;
    const float h = p.crouch ? .65f : 1.f;
    for (int i = 0; i < 6; i++) { const Col c = bladeColor(p.hold - 2, i / 6.f); box(.27f, .95f * h, .2f + i * .065f, .025f, .08f - (i == 5 ? .045f : 0.f), .065f, c.r, c.g, c.b); }
    box(.265f, .95f * h, .1f, .035f, .06f, .1f, .08f, .08f, .08f);
}
static void drawPlayers() {
    fogEnd = 0;
    for (int i = 0; i < MAXP; i++) {
        const Player& p = m.p[i];
        if (i == me || !p.active || (!p.alive && (deadFor[i] > 5 || deadFor[i] <= 0))) continue;
        const float rx = p.x - camX, rz = p.z - camZ, longe = std::hypot(rx, rz);
        if (longe > 4 && rx * std::sin(camYaw) + rz * std::cos(camYaw) < 0) continue;   // atras da camera: nem monta
        lodF = longe > 26 ? .32f : longe > 13 ? .45f : sv.quality == 0 ? .5f : sv.quality == 1 ? .7f : 1.f;
        float h = p.crouch ? 0.65f : 1.0f;
        const Col team = p.team ? Col{.85f,.45f,.1f} : Col{.14f,.32f,.72f};
        if (sv.quality >= 3) box(p.x - .3f, p.y + .01f, p.z - .3f, .6f, .01f, .6f, .14f, .14f, .14f);
        static float lx[MAXP], lz[MAXP], phase[MAXP], moving[MAXP];
        float d = std::hypot(p.x - lx[i], p.z - lz[i]); lx[i] = p.x; lz[i] = p.z;
        if (d < 1) phase[i] += d * 3.5f;
        moving[i] = d > .002f ? .15f : moving[i] - GetFrameTime();
        static const int plain[NSLOT] = {};
        rlPushMatrix(); rlTranslatef(p.x, p.y, p.z); rlRotatef(p.yaw * 57.2958f, 0, 1, 0);
        int cos[6]; for (int c = 0; c < 6; c++) cos[c] = p.cosmetics[c];
        if (!p.alive) { const float fall = std::min(1.f, deadFor[i] * 3); rlTranslatef(0, .2f * fall, 0); rlRotatef(-90 * fall, 1, 0, 0); }
        drawSoldier(team, h, p.alive && moving[i] > 0 ? std::sin(phase[i]) : 0, p.alive && !p.hold ? p.weapon : -1, p.weaponAtt, p.weaponCamo, cos, p.alive && p.plating);
        drawHeldBlade(p);
        rlPopMatrix();
    }
    lodF = 1;
}
// animacao: enrolando a bandagem na mao
static void drawBandage() {
    const float done = 1 - healT / HEAL_TIME;
    const Col skin = {.72f,.52f,.4f}, sleeve = {.2f,.24f,.18f}, cloth = {.95f,.93f,.85f};
    perspective(55, W / (float)H, 0.02f, 10, true);
    float lift = std::min(1.f, std::min(done, 1 - done) * 8);
    rlTranslatef(0, -.34f + .22f * lift, -.5f);
    // braco esquerdo atravessado, palma para a frente
    limb({-.34f, -.14f, .12f}, {-.1f, -.02f, 0}, .055f, .04f, sleeve, 20);
    limb({-.1f, -.02f, 0}, {.0f, .02f, -.01f}, .036f, .028f, skin, 20);
    limb({.0f, .02f, -.01f}, {.065f, .045f, -.015f}, .037f, .034f, skin, 20);
    for (int i = 0; i < 4; i++) limb({.062f, .066f - i * .017f, -.015f}, {.125f, .08f - i * .02f, -.02f}, .0095f, .0075f, skin, 10);
    limb({.02f, .045f, .0f}, {.06f, .095f, .01f}, .012f, .008f, skin, 10);
    // voltas ja enroladas
    const Vector3 a = {-.06f, -.004f, -.004f}, b = {.05f, .04f, -.014f};
    auto along = [&](float t) { return Vector3{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t}; };
    float turns = done * 9;
    for (int i = 0; i < (int)turns; i++) { float t = i / 9.f, r = .033f + .008f * t; limb(along(t), along(t + .085f), r, r + .001f, i % 2 ? cloth : Col{.86f,.84f,.76f}, 20); }
    // mao direita girando o rolo
    float ang = turns * 6.28318f, t = std::min(1.f, turns / 9.f);
    Vector3 o = along(t), roll = {o.x + std::sin(ang) * .012f, o.y + std::cos(ang) * .07f, o.z + std::sin(ang) * .07f};
    limb({roll.x - .015f, roll.y, roll.z}, {roll.x + .015f, roll.y, roll.z}, .024f, .024f, cloth, 20);
    limb(o, roll, .006f, .006f, cloth, 6);
    ball({roll.x + .032f, roll.y - .006f, roll.z + .01f}, .025f, skin);
    limb({roll.x + .032f, roll.y - .006f, roll.z + .01f}, {.34f, -.2f, .13f}, .027f, .05f, sleeve, 20);
}
static void finger(Vector3 a, Vector3 b, Vector3 c, float r, Col col) {
    limb(a, b, r * 1.08f, r, col, 14); ball(b, r, col); limb(b, c, r, r * .85f, col, 14); ball(c, r * .85f, col);
}
static void drawHands(int w) {
    const Col glove = {.15f,.14f,.13f}, pad = {.23f,.21f,.19f}, sleeve = {.24f,.27f,.19f}, cuff = {.13f,.15f,.11f};
    const float g = .045f;                                   // mao direita no cabo
    limb({.022f,-.050f,g + .012f}, {.028f,-.112f,g + .034f}, .021f, .024f, glove, 18); ball({.022f,-.050f,g + .012f}, .021f, glove);
    for (int i = 0; i < 3; i++) { float y = -.068f - .019f * i, z = g + .007f * i;
        finger({.026f,y,z + .016f}, {.019f,y - .003f,z - .025f}, {-.014f,y - .005f,z - .024f}, .0095f, i == 1 ? pad : glove); }
    finger({.024f,-.042f,g}, {.019f,-.040f,g - .045f}, {.003f,-.047f,g - .058f}, .0092f, glove);      // indicador no gatilho
    finger({.008f,-.036f,g + .03f}, {-.022f,-.036f,g + .008f}, {-.024f,-.034f,g - .025f}, .011f, glove);   // polegar
    limb({.028f,-.100f,g + .035f}, {.062f,-.160f,g + .11f}, .027f, .033f, glove, 18);
    limb({.060f,-.156f,g + .105f}, {.075f,-.182f,g + .135f}, .040f, .040f, cuff, 18);
    limb({.072f,-.176f,g + .128f}, {.19f,-.37f,g + .36f}, .038f, .062f, sleeve, 18);
    const float z = FR[w].handZ - (w == 8 ? .02f : 0.f), y = w == 7 ? -.040f : -.034f;                  // mao esquerda no guarda-mao
    limb({-.030f,y - .012f,z + .040f}, {-.014f,y - .022f,z - .030f}, .022f, .019f, glove, 18);
    for (int i = 0; i < 4; i++) { float zz = z - .032f + .021f * i;
        finger({-.012f,y - .022f,zz}, {.023f,y - .012f,zz}, {.030f,y + .018f,zz - .003f}, .0098f, i % 2 ? pad : glove); }
    finger({-.030f,y - .008f,z + .030f}, {-.033f,y + .016f,z}, {-.028f,y + .024f,z - .028f}, .0115f, glove);
    limb({-.032f,y - .018f,z + .038f}, {-.085f,y - .075f,z + .115f}, .024f, .032f, glove, 18);
    limb({-.082f,y - .072f,z + .11f}, {-.105f,y - .098f,z + .14f}, .039f, .039f, cuff, 18);
    limb({-.10f,y - .093f,z + .134f}, {-.23f,-.34f,z + .34f}, .037f, .062f, sleeve, 18);
}
static float ease(float t) { t = std::max(0.f, std::min(1.f, t)); return t * t * (3 - 2 * t); }
static Vector3 mix3(Vector3 a, Vector3 b, float t) { t = ease(t); return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t}; }
static const Col GLOVE = {.14f,.13f,.12f}, GLOVE2 = {.24f,.22f,.19f}, SLEEVE = {.24f,.27f,.19f}, CUFF = {.12f,.14f,.1f};
// mao de luva: palma em p, dedos apontando na direcao d, braco saindo para "elbow"
static void gloveHand(Vector3 p, Vector3 d, Vector3 across, Vector3 elbow) {
    auto at = [&](float a, float c, float back) { return Vector3{p.x + d.x * a + across.x * c, p.y + d.y * a + across.y * c, p.z + d.z * a + across.z * c - back}; };
    ball(p, .023f, GLOVE);
    for (int i = 0; i < 4; i++) { const float c = -.027f + .018f * i; finger(at(.01f, c, 0), at(.045f, c, 0), at(.068f, c, .02f), .0088f, i % 2 ? GLOVE2 : GLOVE); }
    limb(at(0, -.02f, 0), at(0, .02f, 0), .018f, .018f, GLOVE2, 12);
    const Vector3 wrist = {p.x + (elbow.x - p.x) * .2f, p.y + (elbow.y - p.y) * .2f, p.z + (elbow.z - p.z) * .2f};
    limb(p, wrist, .026f, .032f, GLOVE); limb(wrist, {wrist.x + (elbow.x - p.x) * .06f, wrist.y + (elbow.y - p.y) * .06f, wrist.z + (elbow.z - p.z) * .06f}, .039f, .039f, CUFF);
    limb(wrist, elbow, .037f, .065f, SLEEVE);
}
// placa balistica vista de frente: hexagonal no topo, com bordas e etiqueta
static void armorPlate() {
    rlPushMatrix(); rlRotatef(90, 0, 1, 0);
    shape({{-.058f,.105f},{.058f,.105f},{.09f,.068f},{.09f,-.105f},{-.09f,-.105f},{-.09f,.068f}}, .012f, {.2f,.215f,.22f}, .006f);
    shape({{-.047f,.088f},{.047f,.088f},{.072f,.058f},{.072f,-.09f},{-.072f,-.09f},{-.072f,.058f}}, .0135f, {.13f,.14f,.15f}, .003f);
    rlPopMatrix();
    box(-.045f, .012f, .0135f, .09f, .03f, .002f, .78f, .72f, .5f);
    box(-.035f, .022f, .0156f, .07f, .004f, .001f, .12f, .12f, .12f);
    box(-.03f, -.048f, .0135f, .06f, .006f, .002f, .25f, .5f, .95f);
}
// igual ao warzone: a arma abaixa, a mao tira a placa, puxa o colete, enfia a placa e bate no peito
static void drawPlating() {
    const float k = 1 - plateT / PLATE_TIME;
    perspective(55, W / (float)H, 0.02f, 10, true);
    const float open = ease((k - .22f) / .2f) * (1 - ease((k - .7f) / .15f));
    const float in = ease((k - .5f) / .24f), slap = k > .78f ? std::sin((k - .78f) / .22f * 3.14159f) : 0;
    const float shake = k > .7f && k < .8f ? std::sin((k - .7f) * 31.4f) * .008f : slap * -.012f;
    rlPushMatrix(); rlTranslatef(0, .115f + shake, 0);
    // colete no peito: bolso da placa, alcas e porta-carregadores
    const Col cloth = {.27f,.29f,.19f}, dark = {.17f,.19f,.12f}, web = {.11f,.12f,.08f};
    box(-.17f, -.46f, -.53f, .34f, .2f, .02f, dark.r, dark.g, dark.b);                                   // costas do bolso
    for (float x : {-.165f, .12f}) { box(x, -.30f, -.54f, .04f, .07f, .025f, web.r, web.g, web.b); box(x + .006f, -.233f, -.542f, .028f, .012f, .028f, cloth.r, cloth.g, cloth.b); }
    // placa
    if (k > .06f && k < .76f) {
        const Vector3 from = {-.32f,-.46f,-.46f}, show = {-.05f,-.115f,-.52f}, over = {0,-.14f,-.49f}, down = {0,-.43f,-.497f};
        Vector3 pos = k < .34f ? mix3(from, show, (k - .06f) / .28f) : k < .5f ? mix3(show, over, (k - .34f) / .16f) : mix3(over, down, in);
        const float tilt = 1 - ease((k - .06f) / .36f);
        rlPushMatrix(); rlTranslatef(pos.x, pos.y, pos.z); rlRotatef(40 * tilt, 0, 0, 1); rlRotatef(-35 * tilt - 8 * (1 - in), 1, 0, 0);
        armorPlate();
        gloveHand({-.108f,-.02f,.004f}, {.9f,.25f,.2f}, {-.25f,.95f,0}, {-.34f,-.27f,.1f});       // mao esquerda segurando
        rlPopMatrix();
    }
    // frente do bolso (a placa entra por tras dela) abrindo para a frente
    rlPushMatrix(); rlTranslatef(0, -.40f, -.475f); rlRotatef(22 * open, 1, 0, 0);
    box(-.165f, -.08f, 0, .33f, .205f, .016f, cloth.r, cloth.g, cloth.b);
    box(-.165f, .11f, .016f, .33f, .018f, .006f, web.r, web.g, web.b);
    for (int row = 0; row < 3; row++) box(-.15f, .082f - row * .032f, .017f, .3f, .011f, .004f, web.r, web.g, web.b);
    for (float x : {-.13f, -.035f, .06f}) { box(x, -.07f, .016f, .07f, .085f, .028f, dark.r, dark.g, dark.b); box(x, -.005f, .044f, .07f, .022f, .004f, web.r, web.g, web.b); }
    rlPopMatrix();
    // mao direita puxa a frente do colete
    if (k > .1f && k < .86f) {
        const Vector3 rest = {.34f,-.42f,-.42f}, hold = {.12f,-.272f - .012f * open,-.455f + .045f * open};
        const Vector3 h = k < .26f ? mix3(rest, hold, (k - .1f) / .16f) : k < .72f ? hold : mix3(hold, rest, (k - .72f) / .14f);
        gloveHand(h, {-.75f,-.4f,-.45f}, {0,.75f,-.65f}, {h.x + .2f, h.y - .2f, h.z + .2f});
    }
    // mao esquerda bate no peito para travar a placa
    if (k >= .76f) {
        const float t = (k - .76f) / .24f;
        const Vector3 h = {-.06f - .2f * ease((t - .65f) / .35f), -.29f + .09f * (1 - slap) - .2f * ease((t - .65f) / .35f), -.44f + .03f * (1 - slap)};
        gloveHand(h, {.55f,.75f,-.35f}, {.8f,-.55f,0}, {h.x - .2f, h.y - .22f, h.z + .18f});
    }
    rlPopMatrix();
}
// hold 1: so as maos; 2 em diante: faca. swing vai de 0 (parado) ao auge do golpe
static void drawHandsView(int hold, float swing) {
    const Col glove = {.15f,.14f,.13f}, arm = {.24f,.27f,.19f}, skin = {.78f,.57f,.44f};
    rlLoadIdentity();
    if (hold >= 2) {
        rlTranslatef(.16f - swing * .2f, -.14f + swing * .04f, -.38f - swing * .1f); rlRotatef(28 + swing * 40, 0, 1, 0); rlRotatef(-12, 0, 0, 1);
        for (int i = 0; i < 9; i++) {   // parte que corta, em fatias coloridas
            const float z0 = -.04f - i * .022f, z1 = z0 - .022f;
            const float h0 = i < 7 ? .012f : .012f - (i - 6) * .005f, h1 = i + 1 < 7 ? .012f : .012f - (i - 5) * .005f;
            shape({{z0,h0},{z1,h1},{z1,-.02f + (i > 6 ? (i - 6) * .005f : 0.f)},{z0,-.02f + (i > 7 ? .005f : 0.f)}}, .004f, bladeColor(hold - 2, i / 9.f), .001f);
        }
        shape({{-.025f,.025f},{-.042f,.025f},{-.042f,-.034f},{-.025f,-.034f}}, .016f, DARK, .004f);
        shape({{.07f,.01f},{-.025f,.01f},{-.025f,-.024f},{.07f,-.024f}}, .012f, POLY, .007f);
        ball({0, -.012f, .025f}, .035f, glove); limb({0, -.02f, .03f}, {.07f, -.09f, .17f}, .033f, .04f, glove); limb({.07f, -.09f, .17f}, {.2f, -.25f, .36f}, .042f, .062f, arm);
        return;
    }
    for (float sd : {-1.f, 1.f}) {   // duas maos vazias; a direita soca
        const float punch = sd > 0 ? swing : 0.f;
        const Vector3 fist = {sd * (.115f - punch * .09f), -.085f + punch * .045f, -.36f - punch * .2f};
        const Vector3 wrist = {fist.x + sd * .02f, fist.y - .03f, fist.z + .07f};
        ball(fist, .038f, glove);
        for (int k = 0; k < 4; k++) ball({fist.x + (k - 1.5f) * .017f, fist.y + .018f, fist.z - .028f}, .012f, skin);
        limb(wrist, fist, .03f, .034f, glove); limb({sd * .26f, -.3f, -.05f}, wrist, .062f, .034f, arm);
    }
}
static void drawViewModel() {
    fogEnd = 0;
    const int w = curW();
    perspective(60, W / (float)H, 0.02f, 10, true);
    const float free = 1 - ads, run = sprinting ? 1.8f : 1.f;
    float side = 0.13f * free, bx = std::sin(bob) * 0.014f * run * moveAmt * free, by = -std::fabs(std::cos(bob)) * 0.011f * run * moveAmt * free;
    float climb = mantleT > 0 ? std::sin((1 - mantleT / MANTLE_TIME) * 3.14159f) * .2f : 0;
    rlTranslatef(side + bx + swayX * free, (w >= 6 ? -0.115f : -0.14f) * free - sightHeight(w, sv.att[w][SL_SIGHT]) * ads + by + swayY * free - (reloadT > 0 && reloadDur > 0 ? std::sin(std::min(1.f, 1 - reloadT / reloadDur) * 3.14159f) * .16f : 0) - climb - std::max(0.f, drawT) * .55f - landDip * .03f - kick * .012f, -0.34f + ads * .07f + kick * 0.04f - (w >= 6 || w == 1 ? .035f * free + .09f * ads : 0.f));
    if (healT > 0) { drawBandage(); return; }
    if (plateT <= 0 && (m.p[me].hold || (knifeT > 0 && (optKnives >> optKnifeSkin & 1)))) {
        drawHandsView(m.p[me].hold ? m.p[me].hold : 2 + optKnifeSkin, knifeT > 0 ? std::sin(std::min(1.f, (1 - knifeT / .55f) * 1.6f) * 3.14159f) : 0.f); return;
    }
    float plateLow = 0;
    if (plateT > 0) { const float k = 1 - plateT / PLATE_TIME; plateLow = std::min(ease(k / .2f), ease((1 - k) / .14f)); }
    if (plateLow > 0) {   // a arma sai para baixo e para a direita enquanto a placa entra
        rlTranslatef(.16f * plateLow, -.34f * plateLow, .04f * plateLow); rlRotatef(-35 * plateLow, 0, 0, 1); rlRotatef(-30 * plateLow, 1, 0, 0);
    }
    if (knifeT > 0) {   // golpe de faca
        const float k = 1 - knifeT / .55f, swing = std::sin(std::min(1.f, k * 1.6f) * 3.14159f);
        rlLoadIdentity(); rlTranslatef(.16f - swing * .2f, -.14f + swing * .04f, -.38f - swing * .1f); rlRotatef(28 + swing * 40, 0, 1, 0); rlRotatef(-12, 0, 0, 1);
        shape({{-.04f,.012f},{-.2f,.012f},{-.245f,-.004f},{-.2f,-.02f},{-.04f,-.02f}}, .004f, STEEL, .002f);
        shape({{-.025f,.025f},{-.042f,.025f},{-.042f,-.034f},{-.025f,-.034f}}, .016f, DARK, .004f);
        shape({{.07f,.01f},{-.025f,.01f},{-.025f,-.024f},{.07f,-.024f}}, .012f, POLY, .007f);
        const Col glove = {.15f,.14f,.13f}, arm = {.24f,.27f,.19f};
        ball({0, -.012f, .025f}, .035f, glove); limb({0, -.02f, .03f}, {.07f, -.09f, .17f}, .033f, .04f, glove); limb({.07f, -.09f, .17f}, {.2f, -.25f, .36f}, .042f, .062f, arm);
        return;
    }
    if (inspectT > 0) { const float k = std::sin(std::min(1.f, std::min(2.6f - inspectT, inspectT) * 2.2f) * 1.5708f); rlTranslatef(-.07f * k, .02f * k, 0); rlRotatef(38 * k, 0, 1, 0); rlRotatef(-28 * k, 0, 0, 1); }
    if (reloadT > 0 && reloadDur > 0) { const float k = std::sin(std::min(1.f, 1 - reloadT / reloadDur) * 3.14159f); rlRotatef(32 * k, 0, 0, 1); rlRotatef(16 * k, 1, 0, 0); }
    if (sprintPose > .01f) {   // correndo: arma atravessada na frente do corpo
        const float k = sprintPose, sw = std::sin(bob) * moveAmt;
        rlTranslatef((-.075f + sw * .018f) * k, (-.025f + std::fabs(sw) * .012f) * k, .02f * k);
        rlRotatef(48 * k, 0, 1, 0); rlRotatef(-14 * k, 1, 0, 0); rlRotatef((18 + sw * 6) * k, 0, 0, 1);
    }
    if (tacPose > .01f) {   // sprint tatico: arma de pe, ao lado do rosto, bombeando
        const float k = tacPose, sw = std::sin(bob) * moveAmt;
        rlTranslatef((.01f + sw * .012f) * k, (.015f + std::fabs(sw) * .035f) * k, -.03f * k);
        rlRotatef((68 + sw * 7) * k, 1, 0, 0); rlRotatef(20 * k, 0, 0, 1);
    }
    rlRotatef(kick * (3.6f - 2.9f * ads), 1, 0, 0); rlRotatef((flashSeed - .5f) * kick * 4.f * free, 0, 0, 1);   // coice
    if (slideT > 0) { rlTranslatef(-.03f * free, -.012f * free, 0); rlRotatef(24 * free, 0, 0, 1); }   // arma deitada no deslize
    rlRotatef((w >= 6 ? 7.5f : 4.f) * free + swayX * 120 * free - kick * 2.2f, 0, 1, 0);
    gunHi = sv.quality >= 1; fpGun = true; drawGun(w, sv.att[w], sv.camo[w]); fpGun = false; gunHi = false;
    const Col skin = {.72f,.52f,.4f}, sleeve = {.2f,.24f,.18f};
    if (w >= 6 && w < 22 && w != 8 && w != 9 && !builtinScope(w) && sv.att[w][SL_SIGHT] == 0) {   // alca de mira vista por quem atira
        const float z = FR[w].back - .008f, sh = sightHeight(w, 0), top = topY(w);
        if (w != 6) for (float x : {-.011f, .011f}) { rlPushMatrix(); rlTranslatef(x, 0, 0);
            shape({{z + .012f,top - .012f},{z - .012f,top - .012f},{z - .005f,sh + .006f},{z + .005f,sh + .006f}}, .0035f, {.13f,.13f,.15f}, .0015f); rlPopMatrix(); }
    }
    if (w >= 6) drawHands(w);
    else {
    shape({{.02f,-.07f},{.075f,-.08f},{.09f,-.13f},{.035f,-.125f}}, .024f, skin, .01f);   // maos
    shape({{.07f,-.078f},{.3f,-.14f},{.3f,-.22f},{.075f,-.135f}}, .03f, sleeve, .016f);
    if (w != PISTOL) { float z = FR[w].handZ; rlPushMatrix(); rlTranslatef(-.012f, 0, 0);
        shape({{z + .035f,-.02f},{z - .035f,-.02f},{z - .03f,-.055f},{z + .03f,-.055f}}, .024f, skin, .012f); rlPopMatrix(); }
    }
    if (plateT > 0) { rlDrawRenderBatchActive(); rlLoadIdentity(); drawPlating(); return; }
    if (flashT > 0 && sv.att[w][SL_MUZZLE] != 1 && sv.att[w][SL_MUZZLE] < 4) {   // clarao em estrela
        const float z = muzzleZ(w) - .055f, big = (.8f + flashSeed * .5f) * (1 - ads * .45f) * (CAT_OF[w] == 3 || CAT_OF[w] == 4 ? 1.35f : CAT_OF[w] == 6 ? .75f : 1.f);
        rlDrawRenderBatchActive(); rlPushMatrix(); rlTranslatef(0, .018f, z);
        rlBegin(RL_TRIANGLES);
        for (int layer = 0; layer < 2; layer++) {
            const float len = (layer ? .038f : .085f) * big, wid = (layer ? .013f : .022f) * big;
            if (layer) rlColor4f(1, .97f, .78f, 1); else rlColor4f(1, .62f, .12f, .9f);
            for (int i = 0; i < 5; i++) {
                const float a = flashSeed * 6.28f + i * 1.2566f, l = len * (i % 2 ? .65f : 1.f), dz = -layer * .004f;
                rlVertex3f(std::cos(a) * l, std::sin(a) * l, -.015f + dz);
                rlVertex3f(std::cos(a + 1.5708f) * wid, std::sin(a + 1.5708f) * wid, dz);
                rlVertex3f(std::cos(a - 1.5708f) * wid, std::sin(a - 1.5708f) * wid, dz);
            }
            rlVertex3f(0, 0, -.14f * big * (layer ? .6f : 1.f)); rlVertex3f(wid, 0, 0); rlVertex3f(-wid, 0, 0);
            rlVertex3f(0, 0, -.14f * big * (layer ? .6f : 1.f)); rlVertex3f(0, wid, 0); rlVertex3f(0, -wid, 0);
        }
        rlEnd(); rlDrawRenderBatchActive(); rlPopMatrix();
    }
}
static void begin2D() {
    rlDrawRenderBatchActive(); rlDisableDepthTest();
    rlMatrixMode(RL_PROJECTION); rlLoadIdentity(); rlOrtho(0, W, H, 0, 0, 1);
    rlMatrixMode(RL_MODELVIEW); rlLoadIdentity();
}
static void begin3D() {
    rlDrawRenderBatchActive(); rlEnableDepthTest(); rlDisableBackfaceCulling();
}
static void disc(float x, float y, float rx, float ry) {   // elipse 2D cheia
    for (float dy = -ry; dy < ry; dy += 1) { float k = (dy + .5f) / ry, w = rx * std::sqrt(std::max(0.f, 1 - k * k)); quad(x - w, y + dy, w * 2, 1); }
}
static void drawHeadshot(float cx, float y, float t) {
    float a = std::min(1.f, t * 2.5f), k = 1 + std::max(0.f, t - 1.2f) * 2.5f;   // entra grande e encolhe
    auto skull = [&](float grow) {
        disc(cx, y, 34 * k + grow, 30 * k + grow);
        quad(cx - 20 * k - grow, y + 16 * k, 40 * k + grow * 2, 26 * k + grow);
    };
    color(0, 0, 0, .7f * a); skull(4);
    color(.95f, .93f, .86f, a); skull(0);
    color(.08f, .03f, .03f, a);
    disc(cx - 13 * k, y + 4 * k, 10 * k, 9 * k); disc(cx + 13 * k, y + 4 * k, 10 * k, 9 * k);   // olhos
    for (int i = 0; i < 9; i++) quad(cx - (i + 1) * .5f * k, y + (15 + i) * k, (i + 1) * k, k);   // nariz
    for (int i = -2; i <= 2; i++) quad(cx + i * 7 * k - k, y + 30 * k, 2 * k, 12 * k);             // dentes
    color(.9f, .1f, .08f, a); disc(cx - 13 * k, y + 4 * k, 3 * k, 3 * k); disc(cx + 13 * k, y + 4 * k, 3 * k, 3 * k);
    color(0, 0, 0, a); textC(cx + 3, y + 55 * k + 3, "HEAD SHOT", 4.5f * k);
    color(1, .2f, .12f, a); textC(cx, y + 55 * k, "HEAD SHOT", 4.5f * k);
    color(1, 1, 1);
}
static void renderMiniMap(const Player& self) {
    // Radar compacto: mostra paredes, coberturas, aliados e objetivo sem revelar inimigos.
    float size = std::min({184.f, H * .30f, W * .23f});
    if (size < 112.f) return;
    float x0 = W - size - 24.f, y0 = 82.f, cell = size / MS;
    color(0, 0, 0, .62f); quad(x0 - 7, y0 - 7, size + 14, size + 14);
    color(.12f, .17f, .20f, .94f); quad(x0, y0, size, size);
    for (int z = 0; z < MS; ++z) for (int x = 0; x < MS; ++x) {
        char tile = MAPS[mapId][z][x];
        if (tile == '#') { color(.38f, .44f, .48f, .96f); quad(x0 + x * cell, y0 + z * cell, cell - .5f, cell - .5f); }
        else if (tile == 'c') { color(.55f, .43f, .25f, .95f); quad(x0 + x * cell, y0 + z * cell, cell - .5f, cell - .5f); }
    }
    if (m.buy) {
        int bx = 0, bz = 0;
        if (m.planted) { bx = (int)(m.bombX / CELL); bz = (int)(m.bombZ / CELL); }
        else siteCell(bx, bz);
        float px = x0 + (bx + .5f) * cell, py = y0 + (bz + .5f) * cell;
        color(1.f, .76f, .16f, .95f); disc(px, py, 4.5f, 4.5f);
    }
    for (int i = 0; i < MAXP; ++i) {
        const Player& q = m.p[i];
        if (!q.active || !q.alive || i == me) continue;
        if (q.team != self.team && m.mode != M_TRAIN && shotAge[i] <= 2 && radarT <= 0) continue;
        float px = x0 + (q.x / CELL) * cell, py = y0 + (q.z / CELL) * cell;
        color(q.team == self.team ? .25f : 1.f, q.team == self.team ? .9f : .3f, .48f, .95f);
        disc(px, py, 2.8f, 2.8f);
    }
    float px = x0 + (self.x / CELL) * cell, py = y0 + (self.z / CELL) * cell;
    float dx = std::sin(self.yaw) * 6.f, dy = std::cos(self.yaw) * 6.f;
    color(1.f, .72f, .22f, 1.f);
    rlBegin(RL_TRIANGLES);
    rlVertex2f(px + dx, py + dy);
    rlVertex2f(px - dy * .55f - dx * .35f, py + dx * .55f - dy * .35f);
    rlVertex2f(px + dy * .55f - dx * .35f, py - dx * .55f - dy * .35f);
    rlEnd();
    color(.86f, .91f, .96f, .88f); text(x0, y0 - 22, "RADAR  /  " + std::string(MAPNAMES[mapId]), 1.65f);
    color(1, 1, 1);
}

// ===================== BATTLE ROYALE: CAMERA, JOGADORES, MAPA E HUD =====================
static bool brCinematic() { return isBR() && (m.br.t < BR_INTRO || (m.p[me].alive && m.p[me].br < 3)); }
static void brCamera(float& ex, float& ey, float& ez, float& yaw, float& pitch) {
    const Player& p = m.p[me];
    const float t = m.br.t;
    float tx, ty, tz;
    if (t < BR_INTRO) {   // abertura: tres helicopteros chegando na ilha
        const float dx = .7071f, dz = .7071f, s = t * 38;
        tx = 250 + dx * s; ty = 118; tz = 250 + dz * s;
        if (t < 3.2f) { ex = tx + dx * (30 - t * 3) + dz * (13 - t * 2); ez = tz + dz * (30 - t * 3) - dx * (13 - t * 2); ey = 116 + t; }
        else if (t < 6.2f) { const float k = t - 3.2f; ex = tx + dz * 34 - dx * (12 - k * 7); ez = tz - dx * 34 - dz * (12 - k * 7); ey = 122 + k; }
        else { const float k = t - 6.2f; ex = tx - dx * (44 + k * 5) + dz * 6; ez = tz - dz * (44 + k * 5) - dx * 6; ey = 134 + k * 6; tx += dx * 60; tz += dz * 60; ty = 100; }
        const float vx = tx - ex, vy = ty - ey, vz = tz - ez;
        yaw = std::atan2(vx, vz); pitch = std::atan2(vy, std::hypot(vx, vz));
        return;
    }
    yaw = p.yaw; pitch = p.pitch;
    const float cp = std::cos(pitch), back = p.br == 0 ? 46.f : p.br == 1 ? 6.5f : 9.f;
    tx = p.x; ty = p.y + (p.br == 0 ? 3.f : p.br == 1 ? 1.6f : 2.6f); tz = p.z;
    ex = tx - std::sin(yaw) * cp * back; ez = tz - std::cos(yaw) * cp * back; ey = ty - std::sin(pitch) * back;
    ey = std::max(ey, brTerrain(ex, ez) + 1.f);
}
static void brDrawPlayers() {
    for (int i = 0; i < MAXP; i++) {
        const Player& p = m.p[i];
        if (!p.active || p.br == 0 || (i == me && (p.br >= 3 || !p.alive)) || (!p.alive && (deadFor[i] > 8 || deadFor[i] <= 0))) continue;
        const float rx = p.x - camX, rz = p.z - camZ, d = std::hypot(rx, rz);
        if (d > 420 || (d > 6 && camPitch > -.6f && rx * std::sin(camYaw) + rz * std::cos(camYaw) < 0)) continue;
        const Col team = p.team == m.p[me].team ? Col{.14f,.32f,.72f} : Col{.62f + (i % 3) * .08f, .28f + (i % 4) * .06f, .1f};
        if (d > 90) { box(p.x - .25f, p.y, p.z - .18f, .5f, .85f, .36f, .15f, .16f, .14f); box(p.x - .32f, p.y + .85f, p.z - .2f, .64f, .65f, .4f, team.r, team.g, team.b); box(p.x - .16f, p.y + 1.5f, p.z - .16f, .32f, .3f, .32f, .2f, .22f, .18f);
            if (p.br == 2) box(p.x - 3, p.y + 4.6f, p.z - 1, 6, .35f, 2, .85f, .45f, .1f); continue; }
        lodF = d > 30 ? .32f : d > 13 ? .45f : sv.quality == 0 ? .5f : sv.quality == 1 ? .7f : 1.f;
        static float lx[MAXP], lz[MAXP], phase[MAXP], moving[MAXP];
        const float step = std::hypot(p.x - lx[i], p.z - lz[i]); lx[i] = p.x; lz[i] = p.z;
        if (step < 1) phase[i] += step * 2.6f;
        moving[i] = step > .002f ? .15f : moving[i] - GetFrameTime();
        int cos[6]; for (int c = 0; c < 6; c++) cos[c] = p.cosmetics[c];
        static const int plain[NSLOT] = {};
        rlPushMatrix(); rlTranslatef(p.x, p.y, p.z); rlRotatef(p.yaw * 57.2958f, 0, 1, 0);
        if (p.br == 1 && p.alive) brDrawDiver(team);
        else {
            if (!p.alive) { const float fall = std::min(1.f, deadFor[i] * 3); rlTranslatef(0, .2f * fall, 0); rlRotatef(-90 * fall, 1, 0, 0); }
            drawSoldier(team, p.crouch ? .65f : 1.f, p.br == 2 ? .35f : (moving[i] > 0 && p.alive ? std::sin(phase[i]) : 0), p.alive && p.br == 3 && !p.hold ? p.weapon : -1, i == me ? plain : p.weaponAtt, p.weaponCamo, cos, p.alive && p.plating);
            if (p.br == 3) drawHeldBlade(p);
            if (p.br == 2 && p.alive) brDrawChute(team);
        }
        rlPopMatrix();
    }
    lodF = 1;
}
static void brDrawScene() {
    fogEnd = 0;
    brDrawWorld(); brDrawSun();
    if (m.br.t < BR_INTRO + 1) brDrawIntroHelis(m.br.t);
    if (m.br.t >= BR_INTRO && brPlaneAlong(m.br.t) < 1700) { float x, z, yaw; brPlanePos(m.br.t, x, z, yaw); brDrawCargoPlane(x, BR_ALT + (m.p[me].br == 0 ? 0 : 4), z, yaw); }
    brDrawLoot(); brDrawPlayers(); brDrawZone();
}

// ---------- mapa ----------
static void brMapView(float x, float y, float size, float wx0, float wz0, float span, const Player& self) {
    color(0, 0, 0, .7f); quad(x - 5, y - 5, size + 10, size + 10);
    rlDrawRenderBatchActive();
    if (brMapTex.id) { const float k = brMapTex.width / BR_WS; DrawTexturePro(brMapTex, {wx0 * k, wz0 * k, span * k, span * k}, {x, y, size, size}, {0, 0}, 0, WHITE); }
    rlDrawRenderBatchActive();
    const float s = size / span;
    auto in = [&](float px, float py) { return px >= x && px <= x + size && py >= y && py <= y + size; };
    auto ring = [&](float cx, float cz, float r) {
        for (int i = 0; i < 96; i++) {
            const float a = i * .06545f, b = (i + 1) * .06545f;
            const float ax = x + (cx + std::cos(a) * r - wx0) * s, ay = y + (cz + std::sin(a) * r - wz0) * s, bx = x + (cx + std::cos(b) * r - wx0) * s, by = y + (cz + std::sin(b) * r - wz0) * s;
            if (in(ax, ay) && in(bx, by)) line(ax, ay, bx, by);
        }
    };
    color(1, 1, 1, .9f); ring(m.br.ncx, m.br.ncz, m.br.nr);
    color(.75f, .35f, 1.f); ring(m.br.cx, m.br.cz, m.br.r);
    if (m.br.t >= BR_INTRO && brPlaneAlong(m.br.t) < 1100) {
        float px, pz, yaw; brPlanePos(m.br.t, px, pz, yaw);
        color(1, .9f, .3f, .8f);
        for (float d = -1100; d < 1100; d += 45) { const float ax = x + (1000 + std::sin(yaw) * d - wx0) * s, ay = y + (1000 + std::cos(yaw) * d - wz0) * s; if (in(ax, ay)) quad(ax - 1.5f, ay - 1.5f, 3, 3); }
        const float ax = x + (px - wx0) * s, ay = y + (pz - wz0) * s; if (in(ax, ay)) { color(1, 1, 1); disc(ax, ay, 6, 6); }
    }
    for (int i = 0; i < MAXP; i++) {
        const Player& q = m.p[i]; if (i == me || !q.active || !q.alive || q.br == 0) continue;
        const bool mate = q.team == self.team;
        if (!mate && !(shotAge[i] > 2 && std::hypot(q.x - self.x, q.z - self.z) < 150) && radarT <= 0 && uavT <= 0) continue;
        const float px = x + (q.x - wx0) * s, py = y + (q.z - wz0) * s; if (!in(px, py)) continue;
        color(mate ? .3f : 1.f, mate ? .7f : .25f, mate ? 1.f : .2f); disc(px, py, 3.5f, 3.5f);
    }
    const float px = x + (self.x - wx0) * s, py = y + (self.z - wz0) * s, dx = std::sin(self.yaw), dy = std::cos(self.yaw);
    if (in(px, py)) { color(0, 0, 0); disc(px, py, 6, 6); color(1.f, .75f, .2f); disc(px, py, 4, 4); line(px, py, px + dx * 12, py + dy * 12); }
    color(1, 1, 1);
}
static void brMaps() {
    const Player& p = m.p[me];
    const bool big = brMapOpen || (p.br == 0 && p.alive);
    if (big) {
        const float size = std::min(H * .76f, W * .6f), x = p.br == 0 ? W - size - 24.f : (W - size) / 2, y = (H - size) / 2;
        const float sz = p.br == 0 ? std::min(size, H * .5f) : size, xx = p.br == 0 ? W - sz - 24.f : x, yy = p.br == 0 ? 90.f : y;
        brMapView(xx, yy, sz, 0, 0, BR_WS, p);
        for (const auto& q : BR_POI) { color(0, 0, 0, .65f); textC(xx + q.x * sz / BR_WS + 1, yy + q.z * sz / BR_WS - 3, q.name, 1.3f); color(1, 1, 1); textC(xx + q.x * sz / BR_WS, yy + q.z * sz / BR_WS - 4, q.name, 1.3f); }
    } else {
        const float size = std::min({210.f, H * .3f, W * .23f}), span = 340;
        const float wx0 = std::max(0.f, std::min(BR_WS - span, p.x - span / 2)), wz0 = std::max(0.f, std::min(BR_WS - span, p.z - span / 2));
        brMapView(W - size - 22.f, 82, size, wx0, wz0, span, p);
        const char* where = "ILHA STRIKER"; for (const auto& q : BR_POI) if (std::hypot(p.x - q.x, p.z - q.z) < q.r + 30) where = q.name;
        color(1, 1, 1); text(W - size - 22.f, 62, std::string(where) + (touchUI ? "" : "  [M] MAPA"), 1.5f);
    }
}
static std::string brClock(float s) { const int v = std::max(0, (int)std::ceil(s)); return std::to_string(v / 60) + ":" + (v % 60 < 10 ? "0" : "") + std::to_string(v % 60); }
static void brTopHud() {
    const Player& p = m.p[me]; const float cx = W / 2.f;
    int alive = 0; brAliveTeams(&alive);
    color(0, 0, 0, .55f); quad(cx - 170, 8, 340, 62);
    color(1, 1, 1); textC(cx, 16, "VIVOS " + std::to_string(alive) + "     ABATES " + std::to_string(p.kills), 2.4f);
    if (m.br.stage >= 6) { color(.85f, .6f, 1); textC(cx, 46, "ZONA FINAL", 1.8f); }
    else { color(.85f, .6f, 1); textC(cx, 46, std::string(m.br.shrinking ? "ZONA FECHANDO " : "ZONA FECHA EM ") + brClock(m.br.phaseT), 1.8f); }
    color(1, 1, 1);
}
static void brDropHud() {   // abertura, aviao, queda e paraquedas
    const Player& p = m.p[me]; const float cx = W / 2.f, t = m.br.t;
    if (m.br.wait > 0) {
        int humans = 0; for (const auto& q : m.p) if (q.active && !q.bot) humans++;
        color(0, 0, 0, .65f); quad(cx - 330, H * .36f, 660, 150);
        color(1, .75f, .2f); textC(cx, H * .36f + 14, "SALA DE ESPERA", 4);
        color(1, 1, 1); textC(cx, H * .36f + 58, "JOGADORES " + std::to_string(humans) + " / " + std::to_string(m.maxP) + "    COMECA EM " + std::to_string((int)std::ceil(m.br.wait)), 2.4f);
        color(.7f, .85f, 1); textC(cx, H * .36f + 96, "QUEM APERTAR BATTLE ROYALE AGORA CAI NESTA PARTIDA (VAGAS LIVRES VIRAM BOTS)", 1.3f);
        if (!isClient) textC(cx, H * .36f + 122, touchUI ? "TOQUE EM PULAR PARA COMECAR JA" : "ENTER: COMECAR JA", 1.5f);
        return;
    }
    if (t < BR_INTRO) {
        color(0, 0, 0); quad(0, 0, (float)W, H * .11f); quad(0, H * .89f, (float)W, H * .11f + 1);
        const float a = std::min(1.f, std::min(t, BR_INTRO - t));
        color(1, 1, 1, a); textC(cx, H * .15f, "BATTLE ROYALE", 6);
        color(1, .75f, .2f, a); textC(cx, H * .15f + 56, "OPERACAO ILHA STRIKER  -  4 KM2", 2.2f);
        int alive = 0; brAliveTeams(&alive);
        color(1, 1, 1, a); textC(cx, H * .93f, std::to_string(alive) + " OPERADORES  |  SEJA O ULTIMO DE PE", 2);
        if (t < .6f) { color(0, 0, 0, 1 - t / .6f); quad(0, 0, (float)W, (float)H); }
        if (t > BR_INTRO - .5f) { color(0, 0, 0, (t - BR_INTRO + .5f) * 2); quad(0, 0, (float)W, (float)H); }
        color(1, 1, 1); return;
    }
    if (t < BR_INTRO + .6f) { color(0, 0, 0, 1 - (t - BR_INTRO) / .6f); quad(0, 0, (float)W, (float)H); }
    brMaps(); brTopHud();
    if (p.br == 0) {
        float px, pz, yaw; brPlanePos(t, px, pz, yaw);
        color(0, 0, 0, .6f); quad(cx - 190, H * .78f, 380, 56);
        if (brOverIsland(px, pz)) { color(1, .85f, .2f); textC(cx, H * .78f + 10, touchUI ? "TOQUE EM PULAR" : "APERTE  F  PARA PULAR", 3); }
        else { color(.8f, .8f, .8f); textC(cx, H * .78f + 10, "AGUARDE CHEGAR NA ILHA", 2.4f); }
        color(.7f, .9f, 1); textC(cx, H * .78f + 38, touchUI ? "ARRASTE O DEDO PARA OLHAR" : "MOUSE: OLHAR EM VOLTA", 1.4f);
    } else {
        const float h = std::max(0.f, p.y - brTerrain(p.x, p.z));
        color(0, 0, 0, .55f); quad(30, H * .4f, 170, 112);
        color(.7f, .9f, 1); text(44, H * .4f + 12, "ALTITUDE", 1.5f); text(44, H * .4f + 62, "VELOCIDADE", 1.5f);
        color(1, 1, 1); text(44, H * .4f + 32, std::to_string((int)h) + " M", 3); text(44, H * .4f + 82, std::to_string((int)(std::sqrt(velX * velX + velY * velY + velZ * velZ) * 3.6f)) + " KM/H", 2.6f);
        textC(cx, touchUI ? H * .2f : H * .9f, touchUI ? (p.br == 1 ? "QUEDA LIVRE  -  TOQUE EM ABRIR" : "PARAQUEDAS  -  CONTROLE COM O ANALOGICO") : p.br == 1 ? "QUEDA LIVRE  -  W: AVANCAR (OLHE PARA BAIXO PARA MERGULHAR)  -  F: ABRIR PARAQUEDAS" : "PARAQUEDAS  -  W: ACELERAR   S: FREAR   C: CORTAR", 1.6f);
        const float power = std::min(1.f, -velY / 55);   // vento passando
        color(1, 1, 1, .22f * power);
        for (int i = 0; i < 36; i++) { const float a = i * 2.39996f, c = std::cos(a), sn = std::sin(a), ph = std::fmod((float)GetTime() * 2.6f + i * .37f, 1.f), r0 = .7f + ph * .35f;
            line(cx + c * cx * r0, H / 2.f + sn * H / 2.f * r0, cx + c * cx * (r0 + .12f), H / 2.f + sn * H / 2.f * (r0 + .12f)); }
    }
    color(1, 1, 1);
}
static void brGroundHud() {
    const Player& p = m.p[me]; const float cx = W / 2.f, cy = H / 2.f;
    if (p.alive && std::hypot(p.x - m.br.cx, p.z - m.br.cz) > m.br.r) {
        color(.4f, .15f, .75f, .2f); quad(0, 0, (float)W, (float)H);
        color(1, .7f, 1); textC(cx, H * .24f, "FORA DA ZONA! " + std::to_string((int)(std::hypot(p.x - m.br.cx, p.z - m.br.cz) - m.br.r)) + " M", 3);
    }
    if (p.alive && brNear >= 0 && !brTaken(brNear)) {
        const std::string s = std::string(touchUI ? "USAR: PEGAR " : "E  -  PEGAR ") + WEAPONS[brLoot[brNear].weapon].name;
        color(0, 0, 0, .65f); quad(cx - textW(s, 2.2f) / 2 - 14, cy + 72, textW(s, 2.2f) + 28, 34); color(1, .85f, .3f); textC(cx, cy + 80, s, 2.2f);
    }
    if (p.alive) {
        color(.85f, .9f, 1);
        std::string gear; if (p.stim) gear += "X ADRENALINA " + std::to_string(p.stim) + "   "; if (p.uav) gear += "U VANT " + std::to_string(p.uav) + "   "; if (p.revive) gear += "REANIMACAO   "; if (p.bag) gear += "MOCHILA";
        if (!gear.empty() && !touchUI) text(W - 30.f - textW(gear, 1.5f), H - 190.f, gear, 1.5f);
        if (stimT > 0) { color(1, .55f, .15f); textC(cx, H * .7f, "ADRENALINA " + std::to_string((int)stimT + 1), 1.8f); }
        if (uavT > 0) { color(.75f, .5f, 1); textC(cx, H * .7f + 20, "VANT " + std::to_string((int)uavT + 1), 1.8f); }
    }
    if (!p.alive && brPlace > 0) {
        color(0, 0, 0, .55f); quad(cx - 260, H * .2f, 520, 86);
        color(1, .75f, .2f); textC(cx, H * .2f + 14, "VOCE FICOU EM #" + std::to_string(brPlace), 4);
        color(1, 1, 1); textC(cx, H * .2f + 62, touchUI ? "TOQUE EM TROCAR PARA ASSISTIR  -  PAUSA PARA SAIR" : "CLIQUE PARA ASSISTIR OUTRO JOGADOR  -  ESC PARA SAIR", 1.5f);
    }
    color(1, 1, 1);
    brTopHud(); brMaps();
}
static void drawSlots() {
    const Player& p = m.p[me]; if (!p.alive) return;
    const int w1 = p.slot == 0 ? p.weapon : p.weapon2, w2 = p.slot == 0 ? p.weapon2 : p.weapon;
    const std::string n[3] = {std::string("1 ") + (w1 >= 0 ? WEAPONS[w1].name : "---"), std::string("2 ") + (w2 >= 0 ? WEAPONS[w2].name : "---"),
        std::string("3 ") + ((optKnives >> optKnifeSkin & 1) ? "FACA" : "MAOS")};
    float y = H - 242.f;
    for (int i = 0; i < 3; i++) {
        const bool on = p.hold ? i == 2 : i == p.slot;
        const float tw = textW(n[i], 1.5f);
        if (on) color(1.f, .75f, .2f); else color(.6f, .68f, .75f, .85f);
        text(W - tw - 30.f, y, n[i], 1.5f); y += 15;
    }
    color(1, 1, 1);
}
static void renderGame() {
    const Player& p = m.p[me];
    static const float SKY[3][3] = {{.55f,.7f,.85f},{.86f,.55f,.4f},{.05f,.07f,.14f}}, LIGHT[3][3] = {{1,1,1},{1.05f,.82f,.66f},{.34f,.4f,.6f}};
    dayR = LIGHT[cfg.timeOfDay][0]; dayG = LIGHT[cfg.timeOfDay][1]; dayB = LIGHT[cfg.timeOfDay][2];
    clearScreen(SKY[cfg.timeOfDay][0], SKY[cfg.timeOfDay][1], SKY[cfg.timeOfDay][2]); begin3D(); camX = p.x; camZ = p.z;
    const bool br = isBR(), cine = brCinematic();
    const int cw = curW(), sight = sv.att[cw][SL_SIGHT];
    float zoom = builtinScope(cw) && sight == 0 ? (cw == 13 ? 44 : cw == 17 ? 50 : 60) : sight == 3 ? 48 : sight == 4 ? 36 : sight == 2 ? 28 : sight == 1 || sight == 5 || sight == 6 ? 24 : sight == 7 || sight == 12 ? 22 : sight == 8 ? 28 : sight == 9 ? 30 : sight == 10 ? 33 : sight == 11 ? 58 : 18;
    camFov = cine ? sv.fov : sv.fov - ads * zoom + fovKick * (1 - ads) - fovPunch * (.6f + ads * .9f);
    if (br) perspective(camFov, W / (float)H, cine ? .5f : .2f, 4200.f);
    else perspective(camFov, W / (float)H, 0.08f, sv.quality == 0 ? 48.f : sv.quality == 1 ? 75.f : 105.f);
    const float bobY = std::fabs(std::sin(bob)) * (sprinting ? (tacSprint ? .095f : .07f) : .035f) * moveAmt * (1 - ads);
    float eye = p.y + eyeH + bobY - std::sin(landDip * 3.14159f) * .14f, ex = p.x, ez = p.z, yaw = p.yaw, pitch = p.pitch;
    const bool watching = !p.alive && spec >= 0;
    if (watching) {   // camera do espectador atras do colega
        const Player& o = m.p[spec];
        yaw = o.yaw; pitch = -.2f; eye = o.y + 2.3f; ex = o.x; ez = o.z;
        for (float d = .2f; d <= (br ? 4.f : 2.2f); d += .2f) {
            float x = o.x - std::sin(yaw) * d, z = o.z - std::cos(yaw) * d;
            if (br ? brPointSolid(x, eye - .2f, z) : cellH(x, z) > eye - .2f) break;
            ex = x; ez = z;
        }
        camX = ex; camZ = ez;
    }
    if (cine) { brCamera(ex, eye, ez, yaw, pitch); camX = ex; camZ = ez; }
    else if (p.alive) { yaw += swayAimX; pitch += swayAimY; }
    if (cfg.shake && shakeT > 0) { yaw += (frand() - .5f) * shakeT * .05f; pitch += (frand() - .5f) * shakeT * .05f; }
    camYaw = yaw; camPitch = pitch; camEX = ex; camEY = eye; camEZ = ez;
    rlRotatef(watching || !p.alive || cine ? 0 : camRoll * (1 - ads * .7f) + rollPunch, 0, 0, 1);
    rlRotatef(-pitch * 57.2958f, 1, 0, 0);
    rlRotatef(180 - yaw * 57.2958f, 0, 1, 0);
    rlTranslatef(-ex, -eye, -ez);
    if (br) brDrawScene(); else { drawWorld(); drawBomb(); drawPlayers(); }
    drawTracers(); drawExtras3D();
    if (p.alive && aimKind >= 0) {   // trajetoria da granada
        const float pit = p.pitch + .18f; Nade n = {p.x, p.y + eyeH, p.z, std::sin(p.yaw) * std::cos(pit) * 17, std::sin(pit) * 17, std::cos(p.yaw) * std::cos(pit) * 17, 0, me, aimKind};
        for (int i = 0; i < 90; i++) { nadeStep(n, .025f); if (i % 3 == 2) box(n.x - .03f, n.y - .03f, n.z - .03f, .06f, .06f, .06f, 1, .85f, .2f); }
    }
    dayR = dayG = dayB = 1;
    const bool scoped = ((builtinScope(cw) && sight == 0) || sight == 3 || sight == 4 || sight == 11) && ads > .8f;
    if (p.alive && !scoped && !hudHidden && !cine) drawViewModel();
    begin2D();
    if (hudHidden) return;   // H: tela limpa para tirar foto
    if (!cine && !touchUI) drawSlots();
    if (cine && p.alive) { brDropHud(); if (cfg.fps) { color(.6f, 1, .6f); text(W - 110.f, 15, "FPS " + std::to_string(GetFPS()), 1.8f); color(1, 1, 1); } return; }
    float cx = W / 2.f, cy = H / 2.f;
    color(1, 1, 1);
    if (scoped) { color(0, 0, 0); quad(0, 0, cx - H * .45f, (float)H); quad(cx + H * .45f, 0, cx - H * .45f, (float)H); quad(cx - H * .45f, cy - 1, H * .9f, 2); quad(cx - 1, 0, 2, (float)H);
        if (sight == 11) { color(.2f, 1, .45f); line(cx - 12, cy + 14, cx, cy); line(cx, cy, cx + 12, cy + 14); for (int i = 1; i <= 4; i++) quad(cx - 16.f + i * 2, cy + 14.f + i * 18, 32.f - i * 4, 2); color(1, 1, 1); } }
    else if (watching) {}
    else if (ads < .5f) {
        if (!sprinting && plateT <= 0 && !p.plating) drawCrosshair(cx, cy, shotBloom * 9.f + std::min(9.f, std::hypot(velX, velZ) * .9f) + sprintOut * 40.f + (slideT > 0 ? 6.f : 0.f));
    }
    else if (sight >= 6) reticle(sight, cx, cy);
    else {
        color(1, .12f, .1f);
        if (sight == 2) for (int i = 0; i < 48; i++) { float a = i * .1309f; quad(cx + std::cos(a) * 15 - 1, cy + std::sin(a) * 15 - 1, 2, 2); }
        if (!(sight == 0 && (cw >= 6 && cw <= 9))) disc(cx, cy, 3, 3);   // mira de ferro nao tem ponto vermelho
        color(1, 1, 1);
    }
    if (p.alive && (slideT > 0 || tacPose > .3f)) {   // riscos de velocidade nas bordas
        const float power = slideT > 0 ? std::min(1.f, slideSpeed / 10.f) : tacPose * .6f, tm = (float)GetTime();
        color(1, 1, 1, .20f * power);
        for (int i = 0; i < 28; i++) {
            const float a = i * 2.39996f, c = std::cos(a), sn = std::sin(a), ph = std::fmod(tm * 2.6f + i * .37f, 1.f);
            const float r0 = .78f + ph * .25f, r1 = r0 + .09f + .08f * power;
            line(cx + c * cx * r0, cy + sn * cy * r0, cx + c * cx * r1, cy + sn * cy * r1);
        }
        color(1, 1, 1);
    }
    if (hitMark > 0 || hitKill > 0) {   // marcador de acerto: branco = vida, azul = colete, amarelo = cabeca, vermelho = eliminou
        const bool kill = hitKill > 0;
        const float pop = kill ? std::max(0.f, hitKill - .2f) * 40.f : std::max(0.f, hitMark - .08f) * 45.f;
        const float in = 6.f + pop, out = in + (kill ? 13.f : 8.f), th = kill ? 3.f : 2.f;
        for (int pass = 0; pass < 2; pass++) {
            if (pass == 0) color(0, 0, 0, .7f);
            else if (kill) color(1, .12f, .08f); else if (lastHead > 0) color(1, .85f, .1f); else if (hitKind == 1) color(.35f, .75f, 1); else color(1, 1, 1);
            const float o = pass == 0 ? 1.f : 0.f;
            for (int q = 0; q < 4; q++) {
                const float sx = q & 1 ? 1.f : -1.f, sy = q & 2 ? 1.f : -1.f;
                for (float d = in; d < out; d += 1.f) quad(cx + sx * d - th / 2 + o, cy + sy * d - th / 2 + o, th, th);
            }
        }
        color(1, 1, 1);
    }
    if (myTag && !touchUI) drawName(30, H - 156.f, nick, myTag, 1.8f);   // seu nome com etiqueta
    // vida e colete (3 placas)
    color(0, 0, 0, .5f); quad(20, H - 80.f, 310, 62);
    for (int i = 0; i < 3; i++) {
        float fill = std::max(0.f, std::min(1.f, (p.armor - i * 50) / 50));
        color(.25f, .25f, .25f); quad(30 + i * 98.f, H - 70.f, 94, 14);
        color(.25f, .65f, 1); quad(30 + i * 98.f, H - 70.f, 94 * fill, 14);
    }
    color(.25f, .25f, .25f); quad(30, H - 48.f, 290, 20);
    color(.9f, .9f, .9f); quad(30, H - 48.f, 290 * p.hp / 100, 20);
    color(1, 1, 1);
    std::string am = reloadT > 0 ? "..." : std::to_string(ammo) + "/" + std::to_string(magSize(cw));
    if (m.buy) { color(.4f, 1, .4f); text(touchUI ? 225.f : 30.f, touchUI ? 20.f : H - 108.f, "$" + std::to_string(p.money), touchUI ? 2.5f : 3.f); color(1, 1, 1); }
    if (touchUI) {   // municao no meio, acima das armas
        if (!p.hold) {
            textC(cx, H - 110.f, am + "  +" + std::to_string(reserve), 3.4f);
            if (ammo <= std::max(4, magSize(cw) / 5) && reloadT <= 0 && p.alive) { color(1.f, .30f, .20f); textC(cx, H - 132.f, "MUNICAO BAIXA", 1.6f); color(1, 1, 1); }
        }
    } else {
    text(W - 260.f, H - 90.f, WEAPONS[cw].name, 2.5f);
    {   // nivel da arma
        int into = 0, lv = level(cw, &into);
        text(W - 260.f, H - 120.f, std::string(tr(T_LEVEL)) + " " + std::to_string(lv) + "/100", 2);
        color(.25f, .25f, .25f); quad(W - 260.f, H - 101.f, 230, 6);
        color(1, .7f, .2f); quad(W - 260.f, H - 101.f, lv >= 100 ? 230.f : 230.f * into / xpNeed(lv), 6); color(1, 1, 1);
    }
    if (ammo <= std::max(4, magSize(cw) / 5) && reloadT <= 0 && p.alive) {
        color(1.f, .30f, .20f); text(W - 260.f, H - 35.f, "MUNICAO BAIXA", 1.7f);
    }
    text(W - 260.f, H - 60.f, am, 5);
    }
    if (br) brGroundHud(); else {
    renderMiniMap(p);
    textC(cx, 15, std::to_string(m.score[0]) + "  -  " + std::to_string(m.score[1]), 4); }
    if (m.mode == M_RANKED || m.mode == M_ROOM) textC(cx, 52, std::string(tr(T_ROUNDS)) + " " + std::to_string(m.round) + "/" + std::to_string(m.rounds), 2);
    text(20, 20, "K " + std::to_string(p.kills) + "  D " + std::to_string(p.deaths), 2.5f);
    if (m.mode == M_ROOM || m.mode == M_RANKED) {
        int matesAlive=0, foesAlive=0;
        for (const Player& q : m.p) if (q.active && q.alive) (q.team==p.team ? matesAlive : foesAlive)++;
        color(.45f,.78f,1); text(20,48,"ALIADOS: "+std::to_string(matesAlive)+"  |  ADVERSARIOS: "+std::to_string(foesAlive),1.7f);
        color(1,1,1);
    }
    if (brokeMsg > 0) { color(.3f, .75f, 1); textC(cx, cy + 50, tr(T_BROKE), 4); }
    if (killMsg > 0) { color(1, .7f, .2f); textC(cx, cy + 70.f + std::max(0.f, killMsg - 1.3f) * 60.f, "ELIMINADO  +100", 2.6f); }
    color(1, 1, 1);
    if (!touchUI) { text(345, H - 45.f, "E  KIT X" + std::to_string((int)p.kits), 2); text(345, H - 68.f, "4  PLACA X" + std::to_string((int)p.plates), 2); }
    for (int k = 0; k < PLATE_MAX && !touchUI; k++) { if (k < p.plates) color(.3f, .75f, 1); else color(.22f, .24f, .28f); quad(345.f + k * 15, H - 86.f, 11, 13); }
    color(1, 1, 1);
    if (plateT > 0) { textC(cx, H * .57f, L("COLOCANDO PLACA", "COLOCANDO PLACA", "PLATING"), 2); color(.25f, .25f, .25f); quad(cx - 110, H * .57f + 24, 220, 8); color(.3f, .75f, 1); quad(cx - 110, H * .57f + 24, 220 * (1 - plateT / PLATE_TIME), 8); color(1, 1, 1); }
    if (healT > 0) {
        textC(cx, H * .62f, L("ENROLANDO BANDAGEM...", "VENDANDO...", "BANDAGING..."), 2.5f);
        color(.25f, .25f, .25f); quad(cx - 150, H * .62f + 28, 300, 10);
        color(.4f, 1, .4f); quad(cx - 150, H * .62f + 28, 300 * (1 - healT / HEAL_TIME), 10); color(1, 1, 1);
    }
    if (hurtT > 0) {
        float a = std::min(1.f, hurtT / .45f);
        color(.85f, 0, 0, .28f * a); quad(0, 0, (float)W, (float)H);
        color(.85f, 0, 0, .55f * a); quad(0, 0, (float)W, 40); quad(0, H - 40.f, (float)W, 40); quad(0, 40, 40, H - 80.f); quad(W - 40.f, 40, 40, H - 80.f);
    }
    if (headT > 0 && !(m.buy && m.breakTimer > 0)) drawHeadshot(cx, H * .24f, headT);
    drawExtrasHud();
    color(.8f, .85f, .9f); if (!touchUI) text(W - 120.f, H - 72.f, semiAuto ? "SEMI" : "AUTO", 1.6f);
    float px, py;
    if (pingT > 0 && toScreen(pingPos.x, pingPos.y + .3f, pingPos.z, px, py)) {
        color(1, .85f, .1f); disc(px, py, 6, 6); textC(px, py - 22, std::to_string((int)std::hypot(pingPos.x - p.x, pingPos.z - p.z)) + " M", 1.7f);
    }
    if (radarT > 0) { color(.5f, 1, .6f); text(touchUI ? 24.f : W - 260.f, touchUI ? H - 104.f : H - 140.f, "RADAR ATIVO " + std::to_string((int)radarT + 1), 1.7f); }
    if (!p.alive && !deathInfo.empty()) { const std::string a = "ELIMINADO POR "; const float aw = textW(a, 2) + 3, nw = nameW(deathName, deathTag, 2) + 3, x = cx - (aw + nw + textW(deathInfo, 2)) / 2;
        color(1, .6f, .5f); text(x, H - 160.f, a, 2); drawName(x + aw, H - 160.f, deathName, deathTag, 2, 1, .6f, .5f); color(1, .6f, .5f); text(x + aw + nw, H - 160.f, deathInfo, 2); color(1, 1, 1); }
    if (!p.alive && !m.buy && !br) { color(1, 1, 1); textC(cx, H * .4f, "RENASCENDO EM " + std::to_string(std::max(1, (int)std::ceil(3 - deadFor[me]))), 3.5f); }
    color(1, 1, 1);
    if (upMsg > 0) { color(1, .85f, .2f); textC(cx, cy - 90, std::string(L("ARMA SUBIU DE NIVEL!", "ARMA SUBIO DE NIVEL!", "WEAPON LEVEL UP!")), 3); }
    if (!p.alive) {
        color(1, 1, 1);
        if (watching) textC(cx, H - 130.f, std::string(L("ESPECTANDO", "OBSERVANDO", "SPECTATING")) + ": " + (m.p[spec].bot ? "BOT " : "JOGADOR ") + std::to_string(spec) + "  -  " + (touchUI ? "TOQUE EM TROCAR" : L("CLIQUE PARA TROCAR", "CLIC PARA CAMBIAR", "CLICK TO SWITCH")), 2);
        else textC(cx, H - 130.f, L("VOCE FOI ELIMINADO", "HAS SIDO ELIMINADO", "YOU WERE ELIMINATED"), 2.5f);
    }
    if (m.buy && m.freeze > 0) { color(1, .85f, .2f); textC(cx, 80, std::to_string((int)std::ceil(m.freeze)), 8); }
    if (m.buy && m.breakTimer > 0 && m.roundWinner >= 0) {
        color(1, .85f, .2f);
        textC(cx, H * .3f, m.roundWinner == 2 ? "EMPATE" : std::string(m.roundWinner ? L("TIME LARANJA", "EQUIPO NARANJA", "ORANGE TEAM") : L("TIME AZUL", "EQUIPO AZUL", "BLUE TEAM")) + L(" VENCEU O ROUND", " GANA LA RONDA", " WINS THE ROUND"), 4);
        if (m.exploded || m.defused) textC(cx, H * .3f + 50, m.exploded ? L("A BOMBA EXPLODIU", "LA BOMBA EXPLOTO", "THE BOMB EXPLODED") : L("BOMBA DESARMADA", "BOMBA DESACTIVADA", "BOMB DEFUSED"), 3);
    }
    if (m.buy && m.breakTimer <= 0 && m.winner < 0) {
        const bool plant = canPlant(p), defuse = canDefuse(p);
        if (p.team == 1 && !m.planted && p.alive && m.freeze <= 0 && !plant) textC(cx, H - 170.f, L("LEVE A BOMBA ATE O QUADRADO AMARELO", "LLEVA LA BOMBA AL CUADRADO AMARILLO", "TAKE THE BOMB TO THE YELLOW SQUARE"), 1.8f);
        if (plant || defuse) {
            float done = plant ? m.plantT / 3 : m.defuseT / 5;
            textC(cx, H * .66f, touchUI ? (plant ? "SEGURE O BOTAO PLANTAR" : "SEGURE O BOTAO DESARMAR") : plant ? L("SEGURE E PARA PLANTAR", "MANTEN E PARA PLANTAR", "HOLD E TO PLANT") : L("SEGURE E PARA DESARMAR", "MANTEN E PARA DESACTIVAR", "HOLD E TO DEFUSE"), 2.5f);
            color(.25f, .25f, .25f); quad(cx - 150, H * .66f + 30, 300, 12);
            color(.4f, 1, .4f); quad(cx - 150, H * .66f + 30, 300 * std::min(1.f, done), 12); color(1, 1, 1);
        }
        if (m.planted) { color(1, .25f, .15f); textC(cx, 100, std::string(L("BOMBA PLANTADA ", "BOMBA PLANTADA ", "BOMB PLANTED ")) + std::to_string(std::max(0, (int)std::ceil(m.bombT))), 3); color(1, 1, 1); }
    }
    if (m.buy && m.freeze <= 0 && m.breakTimer <= 0 && !m.planted) { color(1, 1, 1); int sec = std::max(0, (int)m.roundTime); textC(cx, 74, std::to_string(sec / 60) + ":" + (sec % 60 < 10 ? "0" : "") + std::to_string(sec % 60), 2); }
    // Placar detalhado: TAB mostra jogadores, equipes, armas e desempenho.
    if (keys[K_TAB] && !br) {
        float panelW = std::min(760.f, W - 40.f), panelH = std::min(500.f, H - 80.f);
        float left = (W - panelW) * .5f, top = (H - panelH) * .5f;
        color(.015f, .025f, .04f, .94f); quad(left, top, panelW, panelH);
        color(1.f, .48f, .16f, .95f); quad(left, top, panelW, 4);
        color(1,1,1); textC(W*.5f, top+16, "PLACAR MULTIPLAYER  |  TAB PARA FECHAR", 2.5f);
        color(.35f,.72f,1); text(left+24,top+52,"TIME AZUL  "+std::to_string(activeTeam(0)),2);
        color(1.f,.55f,.25f); text(left+panelW*.53f,top+52,"TIME LARANJA  "+std::to_string(activeTeam(1)),2);
        color(.72f,.78f,.86f); text(left+24,top+82,"JOGADOR",1.6f); text(left+panelW*.53f,top+82,"JOGADOR",1.6f);
        color(.72f,.78f,.86f); text(left+panelW*.30f,top+82,"K / D",1.6f); text(left+panelW*.80f,top+82,"K / D",1.6f);
        for (int team=0; team<2; ++team) {
            int row=0;
            for (int i=0; i<MAXP; ++i) {
                const Player& q=m.p[i]; if (!q.active || q.team!=team) continue;
                float yy=top+108+row*27.f; if (yy>top+panelH-28) break;
                if (i==me) { color(1.f,.65f,.18f,.22f); quad(left+(team?panelW*.51f:8),yy-3,panelW*.47f,23); }
                color(q.alive? (team?1.f:.42f) : .48f, q.alive? (team?.55f:.72f) : .5f, q.alive? (team?.25f:1.f) : .55f);
                text(left+(team?panelW*.53f:24),yy,playerLabel(q,i)+(q.alive?"":"  [FORA]"),1.7f);
                color(1,1,1); text(left+(team?panelW*.80f:panelW*.30f),yy,std::to_string(q.kills)+" / "+std::to_string(q.deaths),1.7f);
                row++;
            }
        }
        color(.65f,.75f,.85f); textC(W*.5f,top+panelH-24,"MAPA: "+std::string(MAPNAMES[m.map])+"   |   SALA: "+std::to_string(activeHumans())+" HUMANOS",1.6f);
        color(1,1,1);
    }
 }

// ===================== MENUS E LOOP PRINCIPAL =====================
enum Tela { S_MENU, S_PLAY, S_HUB, S_CREATE, S_JOIN, S_PROFILE, S_ARSENAL, S_SETTINGS, S_CLOSET, S_CLOTHSHOP, S_OPTIONS, S_STATS, S_ACH, S_CONTROLS, S_TRAINOPT, S_GALLERY, S_KNIVES, S_HUD, S_GAME };
static int gunView = -1, slotSel = SL_MUZZLE;
static bool shopClosed = false;
static std::string myIp;
static Tela screen = S_MENU;
static std::string ipText = "127.0.0.1", status;
static void rememberIp(const std::string& ip) { std::ofstream f("striker_ip.txt"); f << ip << '\n'; }
static bool paused = false;
static bool rubyRewarded = false;

// Cada jogador credita a recompensa no proprio save quando recebe o resultado final.
// A flag impede que snapshots repetidos do servidor paguem a mesma partida mais de uma vez.
static void processRubyReward() {
    if (rubyRewarded || m.winner < 0) return;
    rubyRewarded = true;
    const bool brWin = m.mode == M_BR && m.winner == 100 + m.p[me].team;
    if (brWin || (m.winner == m.p[me].team && (m.mode == M_RANKED || m.mode == M_ROOM))) {
        sv.rubyCoins += brWin ? 500 : 250;
        writeSave();
    }
    if (m.winner < 2 || m.mode == M_BR) { if (brWin || m.winner == m.p[me].team) { st.wins++; dailyAdd(4, 1); addAccountXp(500); } else { st.losses++; addAccountXp(150); } }
    writeExtra();
}

static void goMenu() { netClose(); screen = S_MENU; paused = false; gunView = -1; writeSave(); writeExtra(); }
static const float BR_WAIT = 30.f;
static void play(int mode) {
    status.clear(); startMatch(mode); netClose();
    if (mode == M_ROOM && !netOpen(true, "")) { status = "PORTA 27777 OCUPADA"; return; }
    if (mode == M_BR) { netOpen(true, ""); m.br.wait = BR_WAIT; scanStart(); }   // sala de espera: procura outra sala e recebe amigos
    resetLocal(); rubyRewarded = false; screen = S_GAME; paused = false; shopClosed = false;
}
static void joinServer(const std::string& ip) {
    m = Match(); me = 0;
    if (netOpen(false, ip)) { if (ip != "127.0.0.1") rememberIp(ip); rubyRewarded = false; resetLocal(); netSilence = 0; screen = S_GAME; status.clear(); shopClosed = false; paused = false; }
    else status = "IP INVALIDO";
}
static void stepper(float x, float y, const std::string& label, int& v, int lo, int hi, int step) {
    color(1, 1, 1); text(x, y + 12, label + ": " + std::to_string(v), 2.5f);
    if (button(x + 360, y, 40, 40, "-")) v = std::max(lo, v - step);
    if (button(x + 410, y, 40, 40, "+")) v = std::min(hi, v + step);
}
// vista lateral ortografica: x da tela = z da arma, y para cima
static void sideView(float sx, float sy, float scale, float zc, float yaw = 0, float pitch = 0) {
    rlDrawRenderBatchActive(); rlEnableDepthTest(); rlDisableBackfaceCulling();
    rlMatrixMode(RL_PROJECTION); rlLoadIdentity(); rlOrtho(0, W, H, 0, -2000, 2000);
    rlMatrixMode(RL_MODELVIEW); rlLoadIdentity();
    rlTranslatef(sx, sy, 0); rlScalef(scale, -scale, scale); rlRotatef(8 + pitch, 1, 0, 0); rlRotatef(yaw, 0, 1, 0); rlTranslatef(-zc, 0, 0); rlRotatef(90, 0, 1, 0);
}
static void gunPicture(int w, float x, float y, float width, float height, const int* att = nullptr, int camo = -1) {
    float zmin = muzzleZ(w) - .05f, zmax = w == PISTOL ? .11f : FR[w].back + .27f;
    float scale = std::min(width / (zmax - zmin), height / (w >= 6 ? .28f : .27f));
    sideView(x + width / 2, y + height * (w >= 6 ? .36f : .42f), scale, (zmin + zmax) / 2);
    drawGun(w, att ? att : sv.att[w], camo >= 0 ? camo : sv.camo[w]);
    begin2D();
}
static void line(float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0, d = std::hypot(dx, dy); if (d < 1) return;
    float nx = -dy / d, ny = dx / d;
    rlBegin(RL_QUADS); rlVertex2f(x0 + nx, y0 + ny); rlVertex2f(x0 - nx, y0 - ny); rlVertex2f(x1 - nx, y1 - ny); rlVertex2f(x1 + nx, y1 + ny); rlEnd();
}
static void levelBar(int w, float x, float y, float width) {
    int into = 0, lv = level(w, &into);
    color(1, 1, 1); text(x, y, std::string(tr(T_LEVEL)) + " " + std::to_string(lv) + "/100   XP " + (lv >= 100 ? std::string("MAX") : std::to_string(into) + "/" + std::to_string(xpNeed(lv))), 2);
    color(.25f, .25f, .25f); quad(x, y + 20, width, 8);
    color(1, .7f, .2f); quad(x, y + 20, lv >= 100 ? width : width * into / xpNeed(lv), 8);
}
// menu de categorias do lado direito (arsenal e loja)
static const char* CATS[] = {"TODAS", "FUZIS", "SUBMETRALHAS", "ESCOPETAS", "SNIPERS", "METRALHADORAS", "PISTOLAS"};
static const int NCAT = 7;
static int catSel = 0;
static std::vector<int> catList() {
    std::vector<int> v; for (int i = 0; i < NW; i++) if (catSel == 0 || CAT_OF[i] == catSel) v.push_back(i);
    return v;
}
static void catMenu(float x, float y, float width, float bh) {
    color(1, .6f, .15f); text(x + 4, y, "CATEGORIAS", 2);
    for (int c = 0; c < NCAT; c++) {
        int n = 0; for (int i = 0; i < NW; i++) if (c == 0 || CAT_OF[i] == c) n++;
        if (button(x, y + 22 + c * (bh + 6), width, bh, std::string(CATS[c]) + " " + std::to_string(n), catSel == c)) catSel = c;
    }
}
// ----- atributos estilo bancada de armas -----
static const int NSTAT = 9;
static const char* STATNAMES[NSTAT] = {"DANO", "CADENCIA", "ALCANCE", "PRECISAO", "CONTROLE DE RECUO", "MOBILIDADE", "VEL. DE MIRA", "RECARGA", "PENTE"};
struct StatSet { float v[NSTAT]; std::string t[NSTAT]; };   // v: barra de 0 a 100 (maior = melhor)
static StatSet statsFor(int w, const int* at) {
    const Weapon& g = WEAPONS[w]; const Mods md = modsFor(w, at);
    auto clip = [](float v) { return std::max(3.f, std::min(100.f, v)); };
    auto num = [](float v) { return std::to_string((int)std::lround(v)); };
    auto sec = [&](float v) { const int d = (int)std::lround(v * 10); return std::to_string(d / 10) + "." + std::to_string(d % 10) + "S"; };
    const int a = at[SL_MAG], mag = a == 1 ? g.mag * 14 / 10 : a == 2 ? g.mag * 2 : g.mag;
    const float range = g.range * md.range, ms = 2300.f / (ADS_RATE[CAT_OF[w]] * md.ads), reload = g.reload * md.reload;
    const float acc = 100.f / (1.f + g.spread * md.spread * 45.f), ctrl = 100.f / (1.f + g.recoil * md.recoil * 55.f);
    const float mob = (md.move * weightSpeed(w) - .65f) * 180.f - (md.sprint - 1.f) * 30.f;
    StatSet s;
    s.v[0] = clip(g.dmg * g.pellets / 1.3f); s.t[0] = num(g.dmg) + (g.pellets > 1 ? "X" + std::to_string(g.pellets) : std::string());
    s.v[1] = clip(60.f / g.delay / 10.f); s.t[1] = num(60.f / g.delay);
    s.v[2] = clip(range / 2.f); s.t[2] = num(range) + "M";
    s.v[3] = clip(acc); s.t[3] = num(acc);
    s.v[4] = clip(ctrl); s.t[4] = num(ctrl);
    s.v[5] = clip(mob); s.t[5] = num(clip(mob));
    s.v[6] = clip(100.f - ms / 5.f); s.t[6] = num(ms) + "MS";
    s.v[7] = clip(100.f - reload * 18.f); s.t[7] = sec(reload);
    s.v[8] = clip(mag / 1.5f); s.t[8] = std::to_string(mag);
    return s;
}
// barra branca; verde = o que a peca ganha, vermelho = o que perde
static void statPanel(float x, float y, float width, float rowH, const StatSet& base, const StatSet& now, const std::string& title) {
    color(0, 0, 0, .55f); quad(x - 10, y - 30, width + 20, rowH * NSTAT + 36);
    color(1, .6f, .15f); text(x, y - 22, title, 1.6f);
    for (int i = 0; i < NSTAT; i++) {
        const float yy = y + i * rowH, a = base.v[i], b = now.v[i];
        const bool up = b > a + .25f, down = b < a - .25f;
        color(.82f, .86f, .92f); text(x, yy, STATNAMES[i], 1.5f);
        if (up) color(.4f, 1, .45f); else if (down) color(1, .38f, .3f); else color(1, 1, 1);
        std::string val = now.t[i];
        if (i >= 3 && i <= 5) {   // notas: mostra o ganho ou a perda
            if (up || down) { const int d = (int)std::lround(b - a); if (d) val += std::string(" (") + (d > 0 ? "+" : "") + std::to_string(d) + ")"; }
        } else if (now.t[i] != base.t[i]) val = base.t[i] + " > " + now.t[i];   // medidas: antes > depois
        text(x + width - textW(val, 1.5f), yy, val, 1.5f);
        const float by = yy + rowH - 12.f;
        color(.22f, .24f, .28f); quad(x, by, width, 5);
        color(1, 1, 1); quad(x, by, width * std::min(a, b) / 100.f, 5);
        if (up) { color(.3f, .95f, .4f); quad(x + width * a / 100.f, by, width * (b - a) / 100.f, 5); }
        if (down) { color(1, .28f, .22f); quad(x + width * b / 100.f, by, width * (a - b) / 100.f, 5); }
    }
    color(1, 1, 1);
}
static float viewYaw = 0, viewPitch = 0, viewZoom = 1;
static bool viewDrag = false, viewSpin = false;
static void renderArsenal() {
    if (button(W - 430.f, 12, 230, 34, optWeapon2 == sv.weapon ? "E A ARMA 2" : "USAR NA TECLA 2", optWeapon2 == sv.weapon)) { optWeapon2 = sv.weapon; writeExtra(); toast("ESTA ARMA VAI NA TECLA 2"); }
    color(1, .6f, .15f); text(40, 26, tr(T_ARSENAL), 4);
    if (gunView < 0) {   // selecao com foto de cada arma
        const int columns = 6;
        const int rows = (NW + columns - 1) / columns;
        const float side = 200;
        float cw = (W - 80.f - side - (columns - 1) * 10.f) / columns;
        float ch = std::max(62.f, (H - 150.f) / rows - 8.f);
        const std::vector<int> list = catList();
        catMenu(W - side - 20.f, 72, side, 44);
        for (int n = 0; n < (int)list.size(); n++) {
            const int i = list[n];
            float x = 30 + (n % columns) * (cw + 10), y = 68 + (n / columns) * (ch + 8);
            bool click = button(x, y, cw, ch, "", sv.weapon == i);
            color(.24f, .27f, .32f); quad(x + 3, y + 3, cw - 6, ch - 6);
            gunPicture(i, x + 14, y + 28, cw - 28, std::max(22.f, ch - 62.f));
            color(1, 1, 1); text(x + 12, y + 12, WEAPONS[i].name, 2);
            { int into = 0, lv = level(i, &into);
              color(1, 1, 1); text(x + 14, y + ch - 34, std::string(tr(T_LEVEL)) + " " + std::to_string(lv), 1.6f);
              color(.12f, .12f, .14f); quad(x + 14, y + ch - 17, cw - 28, 6);
              color(1, .7f, .2f); quad(x + 14, y + ch - 17, lv >= 100 ? cw - 28 : (cw - 28) * into / xpNeed(lv), 6); }
            if (click) { gunView = i; sv.weapon = i; viewYaw = viewPitch = 0; viewZoom = 1; viewDrag = viewSpin = false; }
        }
        if (button(40, H - 70.f, 240, 44, tr(T_BACK))) { screen = S_MENU; writeSave(); }
        return;
    }
    const int w = gunView;
    const float px0 = 320, py0 = 90, pw = W - 510.f, ph = H * .6f;   // area da arma (arraste para girar)
    color(.22f, .25f, .3f); quad(px0, py0, pw, ph);
    color(1, 1, 1); text(40, 70, WEAPONS[w].name, 3); levelBar(w, W - 420.f, 30, 380);
    // camuflagens
    for (int c = 0; c < NC; c++) {
        bool open = camoOpen(w, c);
        std::string lab = open ? CAMOS[c].name : std::string(CAMOS[c].name) + (camoLevel(c) ? " NV " + std::to_string(camoLevel(c)) : " " + std::to_string(CAMOS[c].kills) + " K");
        if (button(W - 176.f, 90 + c * 32.f, 150, 28, lab, sv.camo[w] == c) && open) sv.camo[w] = c;
    }
    float scale = std::min(pw * .80f / .9f, H * 1.1f); const float sx = px0 + pw / 2, sy = H * .39f;
    const float zc = w == PISTOL ? -.05f : (muzzleZ(w) + FR[w].back + .25f) / 2;
    if (w == PISTOL) scale *= 1.6f;
    if (w >= 6) scale *= 1.1f;
    // posicao dos botoes de cada peca (em volta da arma)
    const bool back = std::cos(viewYaw * DEG2RAD) < -.01f;   // virada: os botoes trocam de lado junto
    const float lx[NSLOT] = {sx, back ? px0 + pw - 100 : px0 + 100, back ? px0 + 100 : px0 + pw - 100, px0 + pw * (back ? .28f : .72f), px0 + pw * (back ? .72f : .28f)}, ly[NSLOT] = {112, H * .22f, H * .56f, H * .65f, H * .65f};
    const float spinX = px0 + pw - 250, spinY = py0 + 8;
    // girar: arrastar com o mouse; roda aproxima
    const bool inside = mouseX >= px0 && mouseX <= px0 + pw && mouseY >= py0 && mouseY <= py0 + ph;
    if (pressed[K_LMB] && inside) {
        bool onButton = mouseX >= spinX && mouseY <= spinY + 30;
        for (int k = 0; k < NSLOT; k++) if (hasSlot(w, k) && std::fabs(mouseX - lx[k]) <= 90 && std::fabs(mouseY - ly[k]) <= 18) onButton = true;
        if (!onButton) { viewDrag = true; viewSpin = false; }
    }
    if (!keys[K_LMB]) viewDrag = false;
    static int lastMX = 0, lastMY = 0;
    if (viewDrag && !pressed[K_LMB]) { viewYaw += (mouseX - lastMX) * .6f; viewPitch = std::max(-70.f, std::min(70.f, viewPitch + (mouseY - lastMY) * .4f)); }
    lastMX = mouseX; lastMY = mouseY;
    if (viewSpin) viewYaw += std::min(.05f, GetFrameTime()) * 50.f;
    viewYaw = std::fmod(viewYaw + 360.f, 360.f);
    if (inside && wheel != 0) viewZoom = std::max(.6f, std::min(1.8f, viewZoom + wheel * .1f));
    // a arma nao passa da area quando aproximada
    rlDrawRenderBatchActive(); BeginScissorMode((int)px0, (int)py0, (int)pw, (int)ph);
    sideView(sx, sy, scale * viewZoom, zc, viewYaw, viewPitch); gunHi = sv.quality >= 1; gunTris = 0; drawGun(w, sv.att[w], sv.camo[w]); gunHi = false; begin2D();
    EndScissorMode();
    color(.7f, .7f, .7f); text(px0 + 10, py0 + 8, std::to_string(gunTris) + " TRIANGULOS", 1.3f);
    color(.8f, .85f, .9f); textC(sx, py0 + ph - 34, "ARRASTE PARA GIRAR 360  /  RODA DO MOUSE APROXIMA", 1.4f);
    if (button(spinX, spinY, 130, 28, "GIRO AUTO", viewSpin)) viewSpin = !viewSpin;
    if (button(spinX + 136, spinY, 108, 28, "CENTRAR")) { viewYaw = viewPitch = 0; viewZoom = 1; viewSpin = false; }
    // linhas indicando cada peca (acompanham o giro)
    const float cyaw = std::cos(viewYaw * DEG2RAD), syaw = std::sin(viewYaw * DEG2RAD), cp = std::cos((8 + viewPitch) * DEG2RAD), sp = std::sin((8 + viewPitch) * DEG2RAD);
    for (int k = 0; k < NSLOT; k++) {
        if (!hasSlot(w, k)) continue;
        P2 a = anchor(w, k); const float rz = a.z - zc;
        const float ax = sx + rz * cyaw * scale * viewZoom, ay = sy - (a.y * cp + rz * syaw * sp) * scale * viewZoom;
        color(1, .7f, .2f, .9f);
        if (ax > px0 && ax < px0 + pw && ay > py0 && ay < py0 + ph) { line(ax, ay, lx[k], ly[k]); quad(ax - 4, ay - 4, 8, 8); }
        color(.1f, .11f, .13f); quad(lx[k] - 90, ly[k] - 18, 180, 36);
        if (button(lx[k] - 90, ly[k] - 18, 180, 36, std::string(SLOTNAMES[k]) + ": " + PARTS[k][sv.att[w][k]].name, slotSel == k)) slotSel = k;
    }
    // modelos da peca escolhida
    if (!hasSlot(w, slotSel)) slotSel = SL_SIGHT;
    const int partCount = NPART[slotSel], perRow = partCount > 6 ? 7 : partCount;
    const bool two = partCount > perRow;
    float bw = (W - 24.f - (perRow - 1) * 6.f) / perRow, by0 = H * (two ? .705f : .71f), bh = two ? H * .105f : H * .2f;
    int hovered = -1;
    for (int i = 0; i < partCount; i++) {
        float x = 12 + (i % perRow) * (bw + 6), by = by0 + (i / perRow) * (bh + 5); const Part& pt = PARTS[slotSel][i]; bool open = level(w) >= pt.level;
        bool click = button(x, by, bw, bh, "", sv.att[w][slotSel] == i);
        color(.24f, .27f, .32f); quad(x + 3, by + 3, bw - 6, bh - 6);
        int tmp[NSLOT]; memcpy(tmp, sv.att[w], sizeof tmp); tmp[slotSel] = i;
        P2 a = anchor(w, slotSel); float zz = a.z, yy = a.y;
        if (slotSel == SL_SIGHT) yy = two ? topY(w) + .036f : .085f;
        if (slotSel == SL_STOCK) zz = FR[w].back + .11f;
        if (slotSel == SL_MUZZLE) zz -= .02f;
        if (slotSel == SL_MAG && w == 2) { zz = -.24f; yy = -.02f; }
        float ps = std::min(bw * 2.6f, bh * 4.2f) * (slotSel == SL_STOCK || (slotSel == SL_MAG && w == 2) ? .5f : 1.f);
        if (two) ps *= .92f;
        sideView(x + bw / 2, by + bh * (two ? .5f : .42f) + yy * ps, ps, zz); drawGun(w, tmp, sv.camo[w], slotSel); begin2D();
        color(1, 1, 1); textC(x + bw / 2, by + (two ? 6 : 10), pt.name, two ? 1.6f : 2);
        color(open ? .6f : 1.f, open ? .9f : .4f, open ? .6f : .3f);
        textC(x + bw / 2, by + bh - (two ? 15 : 22), open ? std::string(pt.info) : std::string(L("LIBERA NO NIVEL ", "NIVEL NECESARIO ", "UNLOCKS AT ")) + std::to_string(pt.level), two ? 1.3f : 1.6f);
        if (mouseX >= x && mouseX <= x + bw && mouseY >= by && mouseY <= by + bh) hovered = i;
        if (click && open) sv.att[w][slotSel] = i;
    }
    {   // atributos: com o mouse numa peca compara com a equipada; fora dela compara com a arma de fabrica
        const int zero[NSLOT] = {};
        int tmp[NSLOT]; memcpy(tmp, sv.att[w], sizeof tmp);
        const bool preview = hovered >= 0 && hovered != sv.att[w][slotSel];
        if (preview) tmp[slotSel] = hovered;
        const StatSet base = statsFor(w, preview ? sv.att[w] : zero), now = statsFor(w, tmp);
        statPanel(30, 134, 260, std::min(40.f, (H * .69f - 144.f) / NSTAT), base, now, preview ? std::string("SE EQUIPAR: ") + PARTS[slotSel][hovered].name : std::string("ATRIBUTOS  /  VS FABRICA"));
    }
    if (button(40, H - 56.f, 240, 42, tr(T_BACK))) { gunView = -1; writeSave(); }
}
static void renderShop() {
    Player& p = m.p[me];
    const int columns = 6, rows = (NW + columns - 1) / columns;
    const float side = 190;
    float bw = std::min(260.f, (W - 90.f - side - (columns - 1) * 10.f) / columns);
    float bh = std::min(118.f, std::max(68.f, (H - 230.f) / rows - 10.f));
    float x0 = (W - (columns * bw + (columns - 1) * 10.f + side + 16.f)) / 2.f;
    float y0 = 92.f;
    color(0, 0, 0, .7f); quad(x0 - 20, y0 - 60, columns * bw + side + 106.f, rows * (bh + 10.f) + 126.f);
    color(1, 1, 1); text(x0, y0 - 40, std::string(L("LOJA DE ARMAS", "TIENDA DE ARMAS", "BUY MENU")) + "   $" + std::to_string(p.money), 3);
    const std::vector<int> list = catList();
    catMenu(x0 + columns * (bw + 10) + 6, y0, side, 40);
    for (int n = 0; n < (int)list.size(); n++) {
        const int i = list[n];
        float x = x0 + (n % columns) * (bw + 10), y = y0 + (n / columns) * (bh + 10);
        bool click = button(x, y, bw, bh, "", p.weapon == i);
        color(.24f, .27f, .32f); quad(x + 3, y + 3, bw - 6, bh - 6);
        gunPicture(i, x + 12, y + 27, bw - 24, std::max(12.f, bh - 54.f));
        color(1, 1, 1); text(x + 10, y + 10, WEAPONS[i].name, 2);
        color(p.money >= PRICE[i] ? .4f : 1.f, p.money >= PRICE[i] ? 1.f : .3f, .35f);
        text(x + 10, y + bh - 24, PRICE[i] ? "$" + std::to_string(PRICE[i]) : std::string("GRATIS"), 2);
        if (click) {
            if (isClient) { Packet k = {MAGIC, PK_BUY, me, 0, i, sv.country, 0, p}; sendTo(k, hostAddr); }
            else tryBuy(me, i);
        }
    }
    if (button(W / 2.f - 110, y0 + rows * (bh + 10.f) + 8.f, 220, 40, L("PRONTO", "LISTO", "DONE"))) shopClosed = true;
}
// ===================== EXTRAS: TELAS NOVAS =====================
static std::string onOff(int v) { return v ? "LIGADO" : "DESLIGADO"; }
static void renderOptions() {
    color(1, .6f, .15f); text(40, 26, "MAIS OPCOES", 4);
    static const char* COR[6] = {"BRANCO","VERDE","VERMELHO","CIANO","AMARELO","ROSA"}, *EST[4] = {"CRUZ","PONTO","CIRCULO","CRUZ+PONTO"},
        *DIF[4] = {"FACIL","NORMAL","DIFICIL","INSANO"}, *HORA[3] = {"DIA","TARDE","NOITE"};
    int i = 0;
    auto row = [&](const std::string& label, const std::string& value) {
        const float x = 40 + (i / 11) * 470.f, y = 86 + (i % 11) * 48.f; i++;
        return button(x, y, 450, 40, label + ": " + value);
    };
    auto cyc = [&](const std::string& label, int& v, const std::string& shown, int lo, int hi) { if (row(label, shown)) v = v >= hi ? lo : v + 1; };
    cyc("VOLUME", cfg.volume, std::to_string(cfg.volume), 0, 10);
    cyc("MIRA COR", cfg.crossColor, COR[cfg.crossColor], 0, 5);
    cyc("MIRA ESTILO", cfg.crossStyle, EST[cfg.crossStyle], 0, 3);
    cyc("MIRA TAMANHO", cfg.crossSize, std::to_string(cfg.crossSize), 2, 12);
    cyc("MIRA ABERTURA", cfg.crossGap, std::to_string(cfg.crossGap), 0, 12);
    cyc("INVERTER Y", cfg.invertY, onOff(cfg.invertY), 0, 1);
    cyc("MIRAR COM UM CLIQUE", cfg.adsToggle, onOff(cfg.adsToggle), 0, 1);
    cyc("AGACHAR COM UM TOQUE", cfg.crouchToggle, onOff(cfg.crouchToggle), 0, 1);
    cyc("RECARGA AUTOMATICA", cfg.autoReload, onOff(cfg.autoReload), 0, 1);
    cyc("SENSIBILIDADE NA MIRA", cfg.adsSens, std::to_string(cfg.adsSens), 2, 10);
    cyc("DIFICULDADE DOS BOTS", cfg.difficulty, DIF[cfg.difficulty], 0, 3);
    cyc("HORARIO", cfg.timeOfDay, HORA[cfg.timeOfDay], 0, 2);
    cyc("CHUVA", cfg.rain, onOff(cfg.rain), 0, 1);
    cyc("MOSTRAR FPS", cfg.fps, onOff(cfg.fps), 0, 1);
    cyc("NUMEROS DE DANO", cfg.numbers, onOff(cfg.numbers), 0, 1);
    cyc("BUSSOLA", cfg.compass, onOff(cfg.compass), 0, 1);
    cyc("TREMOR DE TELA", cfg.shake, onOff(cfg.shake), 0, 1);
    cyc("SANGUE", cfg.blood, onOff(cfg.blood), 0, 1);
    cyc("MARCAS DE BALA", cfg.marks, onOff(cfg.marks), 0, 1);
    if (!PHONE) {
    if (row("TELA CHEIA (F11)", onOff(IsWindowFullscreen()))) ToggleFullscreen();
    cyc("CONTROLES DE TOQUE", optTouch, onOff(optTouch), 0, 1); }
    if (optTouch) touchUI = true;
if (!PHONE && !optTouch) touchUI = false;
    if (PHONE) { if (button(520, H - 160.f, 460, 46, "NOME: " + nick + "   (TOQUE PARA MUDAR)")) askText(1, "Seu nome", nick == "VOCE" ? "" : nick, 0); }
    else {
    color(1, 1, 1); text(40, H - 100.f, "SEU APELIDO (DIGITE): " + nick + "_", 2.2f);
    for (char c : typed) if ((isalnum((unsigned char)c) || c == '-' || c == '_') && nick.size() < 12) { if (nick == "VOCE") nick.clear(); nick += (char)toupper((unsigned char)c); }
    if (pressed[K_BACK] && !nick.empty()) nick.pop_back();
    }
    if (touchUI && button(620, H - 62.f, 300, 44, "EDITAR HUD (BOTOES)", true)) screen = S_HUD;
    SetMasterVolume(cfg.volume / 10.f);
    if (button(300, H - 62.f, 300, 44, "RESTAURAR PADRAO")) cfg = Cfg();
    if (button(40, H - 62.f, 240, 44, tr(T_BACK))) { if (nick.empty()) nick = "VOCE"; writeExtra(); screen = S_SETTINGS; }
}
static void renderTrainOptions() {
    color(1, .6f, .15f); text(40, 26, "AJUSTES DO TREINO", 4);
    if (button(40, 100, 460, 46, "QUANTIDADE DE BOTS: " + std::to_string(optBots))) optBots = optBots >= 11 ? 1 : optBots + 2;
    if (button(40, 156, 460, 46, "MUNICAO INFINITA: " + onOff(optInfinite))) optInfinite = !optInfinite;
    if (button(40, 212, 460, 46, "SO TIRO NA CABECA: " + onOff(optHeadOnly))) optHeadOnly = !optHeadOnly;
    if (button(40, 268, 460, 46, "GRAVIDADE BAIXA: " + onOff(optLowGrav))) optLowGrav = !optLowGrav;
    if (button(40, H - 62.f, 240, 44, tr(T_BACK))) { writeExtra(); screen = S_PLAY; }
}
static void renderStats() {
    color(1, .6f, .15f); text(40, 26, "ESTATISTICAS", 4);
    int fav = 0; for (int w = 1; w < NW; w++) if (sv.kills[w] > sv.kills[fav]) fav = w;
    const std::string rows[] = {
        "APELIDO: " + nick, "ELIMINACOES: " + std::to_string(st.kills), "MORTES: " + std::to_string(st.deaths),
        "K/D: " + std::to_string(st.kills * 100 / std::max(1, st.deaths) / 100) + "." + std::to_string(st.kills * 10 / std::max(1, st.deaths) % 10),
        "TIROS: " + std::to_string(st.shots), "PRECISAO: " + std::to_string(st.hits * 100 / std::max(1, st.shots)) + "%",
        "NA CABECA: " + std::to_string(st.heads) + " (" + std::to_string(st.heads * 100 / std::max(1, st.kills)) + "%)",
        "ELIMINACAO MAIS LONGA: " + std::to_string(st.longest) + " M", "MELHOR SEQUENCIA: " + std::to_string(st.bestStreak), "MULTIABATES: " + std::to_string(st.multi),
        "VITORIAS: " + std::to_string(st.wins) + "   DERROTAS: " + std::to_string(st.losses), "FACA: " + std::to_string(st.knife) + "   GRANADA: " + std::to_string(st.nade),
        "BOMBAS PLANTADAS: " + std::to_string(st.plants) + "   DESARMADAS: " + std::to_string(st.defuses),
        "TEMPO DE JOGO: " + std::to_string(st.seconds / 3600) + "H " + std::to_string(st.seconds / 60 % 60) + "MIN", std::string("ARMA FAVORITA: ") + (sv.kills[fav] ? WEAPONS[fav].name : "-")};
    float y = 90; color(1, 1, 1); for (const auto& r : rows) { text(60, y, r, 2.5f); y += 34; }
    if (button(40, H - 62.f, 240, 44, tr(T_BACK))) screen = S_MENU;
}
static void renderAchievements() {
    color(1, .6f, .15f); text(40, 26, "CONQUISTAS E DESAFIOS", 4);
    checkDay(); checkAch();
    color(1, .85f, .3f); text(40, 78, "DESAFIOS DE HOJE", 2.2f);
    for (int s = 0; s < 3; s++) {
        const int type = dailyType(s); const bool done = st.dailyDone >> s & 1;
        const float x = 40 + s * ((W - 80.f) / 3), w = (W - 80.f) / 3 - 10;
        color(done ? .1f : .12f, done ? .3f : .15f, done ? .16f : .2f); quad(x, 102, w, 66);
        color(1, 1, 1); text(x + 10, 112, DAILY[type].name, 1.8f);
        text(x + 10, 140, done ? "COMPLETO" : std::to_string(st.daily[s]) + "/" + std::to_string(DAILY[type].goal) + "   PREMIO " + std::to_string(DAILY[type].reward), 1.6f);
    }
    for (int i = 0; i < NACH; i++) {
        const bool done = st.achMask >> i & 1;
        const float x = 40 + (i % 2) * ((W - 80.f) / 2), y = 182 + (i / 2) * 50.f, w = (W - 80.f) / 2 - 10;
        color(done ? .1f : .09f, done ? .3f : .11f, done ? .16f : .15f); quad(x, y, w, 44);
        color(1, 1, 1); text(x + 10, y + 7, ACH[i].name, 1.8f); color(.7f, .75f, .8f); text(x + 10, y + 27, ACH[i].info, 1.4f);
        color(done ? .5f : 1.f, done ? 1.f : .8f, .4f); text(x + w - 150, y + 16, done ? "OK" : std::to_string(std::min(*ACH[i].value, ACH[i].goal)) + "/" + std::to_string(ACH[i].goal), 1.6f);
    }
    if (button(40, H - 62.f, 240, 44, tr(T_BACK))) screen = S_MENU;
}
static void renderControls() {
    color(1, .6f, .15f); text(40, 26, "CONTROLES", 4);
    static const char* rows[] = {"W A S D  ANDAR", "SHIFT  CORRER", "SHIFT 2X  SPRINT TATICO", "CTRL OU C  AGACHAR / DESLIZAR", "C DE NOVO OU ESPACO NO DESLIZE  CANCELAR", "ESPACO  PULAR / ESCALAR", "BOTAO ESQUERDO  ATIRAR", "BOTAO DIREITO  MIRAR",
        "SHIFT MIRANDO COM LUNETA  PRENDER A RESPIRACAO", "R  RECARREGAR", "V  FACA (PELAS COSTAS ELIMINA)", "G  GRANADA (SEGURE E SOLTE)", "Q  FUMACA", "F  GRANADA DE LUZ", "I  INSPECIONAR A ARMA", "TAB  PLACAR MULTIPLAYER / EQUIPES",
        "E  KIT MEDICO / PLANTAR / DESARMAR", "4  COLOCAR PLACA NO COLETE", "1 E 2 OU RODA  TROCAR DE ARMA (TREINO)", "B  AUTOMATICO / SEMI", "Z  MARCAR LUGAR", "H  ESCONDER A TELA", "F11  TELA CHEIA", "ESC  PAUSA"};
    int i = 0; color(1, 1, 1); for (const char* r : rows) { text(60 + (i / 14) * 620.f, 128 + (i % 14) * 36.f, r, 1.8f); i++; }
    if (button(40, H - 62.f, 240, 44, tr(T_BACK))) screen = S_MENU;
}
static void preview(float t) {   // demonstracao do operador e da arma no lobby
    begin3D(); rlViewport(W * 45 / 100, 0, W * 55 / 100, H); fogEnd = 0;
    perspective(45, (W * .55f) / H, .1f, 20);
    rlTranslatef(0, -.9f, -4.2f); rlRotatef(std::sin(t * .5f) * 35, 0, 1, 0);
    box(-.8f, -.1f, -.8f, 1.6f, .08f, 1.6f, .25f, .27f, .3f);
    rlPushMatrix();
    drawSoldier({.3f,.4f,.24f}, 1, 0, sv.weapon, sv.att[sv.weapon], sv.camo[sv.weapon], sv.equippedCosmetics);
    rlPopMatrix(); begin2D(); rlViewport(0, 0, W, H);
}
static int cosmeticCategory = CAT_HAIR;
static bool cosmeticCamoTab = false;
static void drawRubyIcon(float x, float y, float size) {
    rlBegin(RL_TRIANGLES); rlColor4ub(190,25,65,255);
    rlVertex2f(x, y-size*.42f); rlColor4ub(255,85,120,255); rlVertex2f(x+size*.38f,y-size*.12f); rlColor4ub(120,5,45,255); rlVertex2f(x+size*.22f,y+size*.4f);
    rlColor4ub(235,45,85,255); rlVertex2f(x,y-size*.42f); rlColor4ub(120,5,45,255); rlVertex2f(x+size*.22f,y+size*.4f); rlColor4ub(255,110,145,255); rlVertex2f(x-size*.22f,y+size*.4f);
    rlColor4ub(255,100,140,255); rlVertex2f(x,y-size*.42f); rlColor4ub(255,75,110,255); rlVertex2f(x-size*.38f,y-size*.12f); rlColor4ub(150,10,50,255); rlVertex2f(x-size*.22f,y+size*.4f); rlEnd();
}
static void renderCosmeticScreen(bool closet) {
    color(1,.65f,.22f); text(36,24,closet ? "COFRE DE ROUPAS" : "LOJA DE ROUPAS",4);
    drawRubyIcon(W-190,42,24); color(1,1,1); text(W-165,32,std::to_string(sv.rubyCoins),2.6f);
    float tabW = (W-270.f)/6.f;
    for (int c=0;c<6;c++) if (button(40+c*tabW,82,tabW-6,38,COS_CATEGORY[c],!cosmeticCamoTab && cosmeticCategory==c)) { cosmeticCategory=c; cosmeticCamoTab=false; }
    if(!closet && button(W-220,82,180,38,"CAMUFLAGENS",cosmeticCamoTab)) cosmeticCamoTab=true;
    if(!closet && button(W-220,44,180,32,"FACAS")) { screen=S_KNIVES; return; }
    const int c=cosmeticCategory;
    const float gap=12, cardW=(W-80.f-5*gap)/6.f, cardY=150, cardH=H-250.f;
    if(cosmeticCamoTab && !closet) {
        for(int r=0;r<2;r++) {
            float x=80+r*330.f; int ci=r==0?CAMO_RUBY:CAMO_MYTHIC; Color glow=r==0?Color{245,55,85,255}:Color{155,75,255,255};
            color(glow.r/255.f,glow.g/255.f,glow.b/255.f,.24f); quad(x-4,cardY-4,300,cardH+8);
            color(.07f,.08f,.11f); quad(x,cardY,292,cardH);
            color(glow.r/255.f,glow.g/255.f,glow.b/255.f); quad(x,cardY,292,5);
            color(1,1,1); textC(x+146,cardY+80,CAMOS[ci].name,3);
            color(glow.r/255.f,glow.g/255.f,glow.b/255.f); textC(x+146,cardY+130,r==0?"LENDARIO":"MITICO",2.5f);
            int price=r==0?6500:9500; drawRubyIcon(x+118,cardY+171,16); text(x+137,cardY+160,std::to_string(price),2.2f);
            bool own=sv.premiumCamoOwned[r]!=0;
            if(button(x+35,cardY+cardH-52,222,38,own?"DESBLOQUEADA":"COMPRAR",own)) {
                if(!own && sv.rubyCoins>=price){sv.rubyCoins-=price;sv.premiumCamoOwned[r]=1;writeSave();}
            }
        }
    } else for (int r=0;r<6;r++) {
        float x=40+r*(cardW+gap); Color glow=cosmeticGlow(r);
        color(glow.r/255.f,glow.g/255.f,glow.b/255.f,.22f); quad(x-3,cardY-3,cardW+6,cardH+6);
        color(.075f,.085f,.11f); quad(x,cardY,cardW,cardH);
        color(glow.r/255.f,glow.g/255.f,glow.b/255.f,.95f); quad(x,cardY,cardW,4);
        // Icone estilizado da peca com brilho da raridade.
        Color ic=cosmeticColor(c,r); color(ic.r/255.f,ic.g/255.f,ic.b/255.f);
        if(c==CAT_HAIR){ DrawCircle((int)(x+cardW/2),(int)(cardY+63),24,ic); color(.9f,.72f,.55f); quad(x+cardW/2-17,cardY+62,34,29); }
        else if(c==CAT_HAT){ DrawCircle((int)(x+cardW/2),(int)(cardY+55),22,ic); quad(x+cardW/2-31,cardY+65,62,8); }
        else if(c==CAT_MASK){ DrawCircle((int)(x+cardW/2),(int)(cardY+61),27,Color{180,155,135,255}); color(ic.r/255.f,ic.g/255.f,ic.b/255.f); quad(x+cardW/2-25,cardY+60,50,23); }
        else if(c==CAT_SHIRT){ DrawRectangle((int)(x+cardW/2-25),(int)(cardY+35),50,58,ic); }
        else if(c==CAT_PANTS){ DrawRectangle((int)(x+cardW/2-24),(int)(cardY+32),48,65,ic); color(.07f,.08f,.1f); quad(x+cardW/2-2,cardY+65,4,32); }
        else { DrawRectangle((int)(x+cardW/2-26),(int)(cardY+48),52,36,ic); color(.1f,.1f,.12f); quad(x+cardW/2-27,cardY+78,54,8); }
        color(1,1,1); textC(x+cardW/2,cardY+112,COS_NAMES[c][r],1.65f);
        color(glow.r/255.f,glow.g/255.f,glow.b/255.f); textC(x+cardW/2,cardY+137,COS_RARITY[r],1.7f);
        color(.85f,.85f,.9f); drawRubyIcon(x+cardW/2-25,cardY+168,14); text(x+cardW/2-8,cardY+158,std::to_string(COS_PRICE[r]),1.7f);
        color(.72f,.76f,.82f); textC(x+cardW/2,cardY+181,(r<2?"VISUAL 4/10":r<4?"VISUAL 7/10":"VISUAL 10/10"),1.6f);
        bool owned=sv.ownedCosmetics[c][r]!=0, equipped=sv.equippedCosmetics[c]==r;
        bool click=button(x+8,cardY+cardH-48,cardW-16,36,closet?(equipped?"EQUIPADO":(owned?"EQUIPAR":"BLOQUEADO")):(owned?"COMPRADO":"COMPRAR"),equipped);
        if(click){
            if(closet){ if(owned){sv.equippedCosmetics[c]=equipped?-1:r; for(int i=0;i<6;i++)m.p[me].cosmetics[i]=(signed char)sv.equippedCosmetics[i]; writeSave();} }
            else if(!owned && sv.rubyCoins>=COS_PRICE[r]){sv.rubyCoins-=COS_PRICE[r];sv.ownedCosmetics[c][r]=1;writeSave();}
        }
    }
    if(!closet){ color(.72f,.76f,.82f); text(42,H-78,"Ganhe 250 ao vencer uma partida competitiva ou sala.",1.8f); text(42,H-52,"Recarga com dinheiro real: indisponivel nesta versao (sem pagamento integrado).",1.6f); }
    if(button(40,H-42,180,34,"VOLTAR")){screen=S_MENU;writeSave();}
}

static void renderKnives() {
    color(1,.65f,.22f); text(36,24,"LOJA DE FACAS",4);
    drawRubyIcon(W-190,42,24); color(1,1,1); text(W-165,32,std::to_string(sv.rubyCoins),2.6f);
    color(.72f,.76f,.82f); text(38,70,"COM A FACA EQUIPADA - A TECLA 3 PUXA ELA. SEM FACA - A TECLA 3 DEIXA SO AS MAOS.",1.5f);
    const float cw = std::min(300.f, (W - 120.f) / 3), x0 = (W - cw * 3 - 40) / 2;
    for (int k = 0; k < 3; k++) {
        const float x = x0 + k * (cw + 20), y = 110, h = H - 200.f;
        color(.075f,.085f,.11f,.95f); quad(x, y, cw, h);
        for (int i = 0; i < 24; i++) { const Col c = bladeColor(k, i / 24.f); color(c.r, c.g, c.b); const float bw = (cw - 110) / 24.f, t = i > 18 ? (i - 18) * 4.f : 0.f; quad(x + 20 + (23 - i) * bw, y + h * .35f + t, bw + 1, 30 - t); }
        color(.2f,.2f,.22f); quad(x + cw - 90, y + h * .35f - 12, 10, 54); color(.09f,.09f,.1f); quad(x + cw - 80, y + h * .35f + 2, 62, 24);
        color(1,1,1); textC(x + cw / 2, y + h * .6f, KNIFE_NAME[k], 2.6f);
        const bool own = optKnives >> k & 1;
        if (!own) { drawRubyIcon(x + cw / 2 - 34, y + h * .72f + 8, 15); color(1,1,1); text(x + cw / 2 - 16, y + h * .72f, std::to_string(KNIFE_PRICE[k]), 2); }
        if (button(x + 20, y + h - 54, cw - 40, 40, own ? (optKnifeSkin == k ? "EQUIPADA" : "EQUIPAR") : "COMPRAR", own && optKnifeSkin == k)) {
            if (own) optKnifeSkin = k;
            else if (sv.rubyCoins >= KNIFE_PRICE[k]) { sv.rubyCoins -= KNIFE_PRICE[k]; optKnives |= 1 << k; optKnifeSkin = k; writeSave(); }
            else toast("RUBY INSUFICIENTE");
            writeExtra();
        }
    }
    if (button(40, H - 62.f, 200, 40, "VOLTAR")) screen = S_CLOTHSHOP;
}
static void drawMenuAtmosphere(float t) {
    // Grade tecnica discreta e particulas lentas para dar profundidade ao menu.
    color(.10f, .15f, .21f, .34f);
    for (int i = 0; i < 11; ++i) { float x = (float)i * (W / 10.f); quad(x, 0, 1, (float)H); }
    color(.13f, .20f, .27f, .22f);
    for (int i = 0; i < 8; ++i) { float y = (float)i * (H / 7.f); quad(0, y, (float)W, 1); }
    for (int i = 0; i < 6; ++i) {
        float x = W * .53f + i * 48.f + std::sin(t * .35f + i) * 13.f;
        color(1.f, .43f, .12f, .025f); quad(x, 0, 2, (float)H);
    }
    for (int i = 0; i < 24; ++i) {
        float phase = t * (.18f + (i % 5) * .035f) + i * 2.399f;
        float x = std::fmod(i * 71.f + std::sin(phase) * 42.f + W, (float)W);
        float y = std::fmod(i * 43.f + t * (5.f + i % 4) + H, (float)H);
        float r = 1.f + (i % 3) * .55f;
        color(1.f, .55f, .22f, .12f + (i % 4) * .035f); disc(x, y, r, r);
    }
    color(1.f, .48f, .16f, .75f); quad(40, 108, 76, 3);
    color(1.f, 1.f, 1.f);
}

// ===================== PERFIL, LOBBY, MODOS E GALERIA =====================
static unsigned int viewId = 0;          // 0 = meu perfil; senao, perfil de outro jogador
static float lobbyYaw = 0; static bool lobbyDrag = false; static int lobbyScroll = 0;

static void flatBox(float x, float y, float w, float h, float r, float g, float b, float a) { color(r, g, b, a); quad(x, y, w, h); }
static void gradient(float x, float y, float w, float h, Color top, Color bot) {
    rlBegin(RL_QUADS);
    rlColor4ub(top.r, top.g, top.b, top.a); rlVertex2f(x, y); rlColor4ub(bot.r, bot.g, bot.b, bot.a); rlVertex2f(x, y + h);
    rlVertex2f(x + w, y + h); rlColor4ub(top.r, top.g, top.b, top.a); rlVertex2f(x + w, y);
    rlEnd();
}
static bool over(float x, float y, float w, float h) { return mouseX >= x && mouseX <= x + w && mouseY >= y && mouseY <= y + h; }
static void drawPhoto(float x, float y, float size, Texture2D tex, bool has, const std::string& name) {
    flatBox(x - 3, y - 3, size + 6, size + 6, .62f, .32f, 1.f, 1);
    if (has && tex.id) DrawTexturePro(tex, {0, 0, (float)tex.width, (float)tex.height}, {x, y, size, size}, {0, 0}, 0, WHITE);
    else {   // sem foto: inicial do nome
        flatBox(x, y, size, size, .2f, .12f, .32f, 1);
        color(.85f, .72f, 1); textC(x + size / 2, y + size * .28f, name.empty() ? std::string("?") : name.substr(0, 1), size / 14.f);
    }
    color(1, 1, 1);
}
static void accountBar(float x, float y, float width, int xp) {
    int into = 0; const int lv = accLevel(xp, &into);
    flatBox(x, y, width, 8, .2f, .18f, .28f, 1);
    flatBox(x, y, lv >= 100 ? width : width * into / accNeed(lv), 8, .72f, .42f, 1.f, 1);
    color(1, 1, 1);
}
static bool isFriend(unsigned int id) { return std::find(friendIds.begin(), friendIds.end(), id) != friendIds.end(); }
static void addFriend(unsigned int id) {
    if (!id || id == profileId || isFriend(id) || friendIds.size() >= 64) { toast("ID INVALIDO OU JA ADICIONADO"); return; }
    friendIds.push_back(id); saveProfile(); toast("AMIGO ADICIONADO");
}
static void joinFriend(const Peer& p) {
    if (p.card.country != sv.country) { status = "SERVIDOR DE OUTRO PAIS: MUDE NAS CONFIGURACOES"; return; }
    joinServer(p.ip);
}

static void lobbyBackground(float t) {
    gradient(0, 0, (float)W, H * .72f, {14, 8, 34, 255}, {74, 34, 128, 255});
    gradient(0, H * .72f, (float)W, H * .28f, {48, 22, 84, 255}, {10, 6, 22, 255});
    for (int i = 0; i < 7; i++) {   // fachos de luz
        const float x = W * (.12f + i * .127f) + std::sin(t * .4f + i * 1.7f) * 40;
        rlBegin(RL_QUADS);
        rlColor4ub(190, 130, 255, 34); rlVertex2f(x - 6, 0); rlColor4ub(190, 130, 255, 0); rlVertex2f(x - 70, H * .72f);
        rlVertex2f(x + 70, H * .72f); rlColor4ub(190, 130, 255, 34); rlVertex2f(x + 6, 0);
        rlEnd();
    }
    for (int i = 0; i < 40; i++) {
        const float x = std::fmod(i * 97.f + std::sin(t * .3f + i) * 30 + W, (float)W), y = H - std::fmod(i * 53.f + t * (8 + i % 5 * 3), (float)H);
        color(.82f, .6f, 1.f, .25f); disc(x, y, 1.6f, 1.6f);
    }
    color(1, 1, 1);
}
static void lobbyCharacter() {
    begin3D(); fogEnd = 0;
    perspective(36, W / (float)H, .1f, 30);
    rlTranslatef(-.05f, -.98f, -4.3f); rlRotatef(7, 1, 0, 0); rlRotatef(lobbyYaw + 14, 0, 1, 0);
    rlBegin(RL_TRIANGLES);   // plataforma redonda
    for (int ring = 0; ring < 3; ring++) {
        const float r = .95f - ring * .16f, y = -.06f + ring * .012f;
        for (int i = 0; i < 40; i++) {
            const float a = i * .15708f, b = a + .15708f;
            if (ring == 1) rlColor4f(.66f, .36f, 1.f, 1); else rlColor4f(.17f + ring * .03f, .11f, .28f + ring * .04f, 1);
            rlVertex3f(0, y, 0); rlVertex3f(std::sin(a) * r, y, std::cos(a) * r); rlVertex3f(std::sin(b) * r, y, std::cos(b) * r);
        }
    }
    rlEnd();
    rlPushMatrix();
    drawSoldier({.42f, .24f, .66f}, 1, 0, sv.weapon, sv.att[sv.weapon], sv.camo[sv.weapon], sv.equippedCosmetics);
    rlPopMatrix(); begin2D();
}

static void renderLobby(float t) {
    lobbyBackground(t); lobbyCharacter();
    const float side = 300;
    // girar o personagem arrastando
    if (pressed[K_LMB] && over(230, 150, W - 230 - side - 30, H - 230.f)) lobbyDrag = true;
    static int lastX = 0;
    if (!keys[K_LMB]) lobbyDrag = false;
    else if (lobbyDrag && !pressed[K_LMB]) lobbyYaw += (mouseX - lastX) * .7f;
    lastX = mouseX;
    // cartao do perfil (canto superior esquerdo): clique abre o perfil
    const bool hov = over(14, 14, 330, 92);
    flatBox(14, 14, 330, 92, .08f, .05f, .16f, hov ? .98f : .86f); flatBox(14, 104, 330, 3, .66f, .36f, 1, 1);
    drawPhoto(26, 24, 72, myPhoto, hasPhoto, nick);
    drawName(112, 26, nick, myTag, 2.2f);
    color(.86f, .76f, 1); text(112, 54, "NIVEL " + std::to_string(accLevel(accXp)) + "   RANK " + std::to_string(sv.rank), 1.6f);
    accountBar(112, 74, 214, accXp);
    color(.65f, .65f, .75f); text(112, 88, "ID " + std::to_string(profileId), 1.3f);
    if (hov && pressed[K_LMB]) { viewId = 0; screen = S_PROFILE; if (uiSound) PlaySound(sndUi); }
    color(1, 1, 1); textC(W / 2.f, 22, "PROJECT STRIKER", 4);
    color(.78f, .68f, .95f); textC(W / 2.f, 58, touchUI ? "MOBILE 0.1" : "VERSAO 1.3", 1.5f);
    // rubis e configuracoes
    flatBox(W - 314.f, 18, 140, 40, .08f, .05f, .16f, .9f); drawRubyIcon(W - 294.f, 38, 18); color(1, 1, 1); text(W - 274.f, 31, std::to_string(sv.rubyCoins), 2);
    if (button(W - 166.f, 18, 150, 40, tr(T_SETTINGS))) screen = S_SETTINGS;
    // menu da esquerda
    float y = 130;
    auto item = [&](const char* label) { const bool r = button(14, y, 200, 46, label); y += 54; return r; };
    if (item("LOJA")) screen = S_CLOTHSHOP;
    if (item("COFRE")) screen = S_CLOSET;
    if (item(tr(T_ARSENAL))) { screen = S_ARSENAL; gunView = -1; }
    if (item("CONQUISTAS")) screen = S_ACH;
    if (item("ESTATISTICAS")) screen = S_STATS;
    if (!touchUI && item("CONTROLES")) screen = S_CONTROLS;
    if (touchUI && item("EDITAR HUD")) screen = S_HUD;
    if (PHONE && !storageState && button(W / 2.f - 300.f, H - 92.f, 600, 50, "SALVAR PROGRESSO NO CELULAR (PERMITIR)", true)) { askStorage(); storageT = 1; }
    if (item(tr(T_QUIT))) running = false;
    // lista de amigos (lado direito)
    const float fx = W - side - 14, fy = 74, fh = H - fy - 206;
    flatBox(fx, fy, side, fh, .07f, .04f, .14f, .86f); flatBox(fx, fy, 3, fh, .66f, .36f, 1, 1);
    int online = 0; for (unsigned int id : friendIds) if (findPeer(id)) online++;
    color(1, 1, 1); text(fx + 12, fy + 10, "AMIGOS  " + std::to_string(online) + "/" + std::to_string(friendIds.size()), 2);
    if (button(fx + side - 92, fy + 4, 86, 28, "ATUALIZAR")) cardRefresh();
    struct Row { unsigned int id; const Peer* peer; bool friendRow; };
    std::vector<Row> rows;
    for (unsigned int id : friendIds) if (findPeer(id)) rows.push_back({id, findPeer(id), true});
    for (unsigned int id : friendIds) if (!findPeer(id)) rows.push_back({id, nullptr, true});
    for (const auto& p : peersOnline) if (p.age < 12.f && !isFriend(p.card.id)) rows.push_back({p.card.id, &p, false});
    const float rowH = 56, listY = fy + 40, listH = fh - 40 - 66;
    const int fit = std::max(1, (int)(listH / rowH));
    if (over(fx, fy, side, fh) && wheel != 0) lobbyScroll -= (int)wheel;
    lobbyScroll = std::max(0, std::min(lobbyScroll, std::max(0, (int)rows.size() - fit)));
    if (rows.empty()) { color(.7f, .66f, .8f); text(fx + 12, listY + 12, "NINGUEM AINDA.", 1.6f); text(fx + 12, listY + 34, "ADICIONE PELO ID ABAIXO", 1.3f); }
    for (int i = 0; i < fit && i + lobbyScroll < (int)rows.size(); i++) {
        const Row& r = rows[i + lobbyScroll]; const float ry = listY + i * rowH;
        const bool on = r.peer != nullptr;
        flatBox(fx + 8, ry, side - 14, rowH - 6, on ? .17f : .11f, on ? .1f : .09f, on ? .3f : .15f, .95f);
        const std::string name = on ? std::string(r.peer->card.nick) : std::string("ID ") + std::to_string(r.id);
        drawPhoto(fx + 15, ry + 6, 38, on ? r.peer->photo : Texture2D{}, on && r.peer->card.hasPhoto, on ? name : "?");
        drawName(fx + 62, ry + 8, name, on ? r.peer->card.tag : 0, 1.5f, on ? 1.f : .6f, on ? 1.f : .6f, on ? 1.f : .65f);
        if (!r.friendRow) color(.7f, .8f, 1); else if (on) color(.45f, 1, .5f); else color(.55f, .55f, .6f);
        text(fx + 62, ry + 30, on ? "NV " + std::to_string(accLevel(r.peer->card.accXp)) + (r.friendRow ? "  ONLINE" : "  NA REDE") : std::string("OFFLINE"), 1.3f);
        const float bx = fx + side - 76;
        bool used = false;
        if (!r.friendRow) { if (over(bx, ry + 22, 66, 24)) used = true; if (button(bx, ry + 22, 66, 24, "+ ADD")) addFriend(r.id); }
        else if (on && r.peer->card.hosting) { if (over(bx, ry + 22, 66, 24)) used = true; if (button(bx, ry + 22, 66, 24, "ENTRAR", true)) joinFriend(*r.peer); }
        if (!used && pressed[K_LMB] && over(fx + 8, ry, side - 14, rowH - 6)) { viewId = r.id; screen = S_PROFILE; }
    }
    const float iy = fy + fh - 58;
    color(.8f, .72f, 1); text(fx + 12, iy, "ADICIONAR PELO ID:", 1.3f);
    if (PHONE) { if (button(fx + 10, iy + 18, side - 20, 34, "DIGITAR O ID DO AMIGO")) askText(2, "ID do amigo", "", 1); }
    else {
    for (char c : typed) if (c >= '0' && c <= '9' && friendInput.size() < 9) friendInput += c;
    if (pressed[K_BACK] && !friendInput.empty()) friendInput.pop_back();
    flatBox(fx + 10, iy + 18, side - 96, 32, .16f, .12f, .24f, 1); color(1, 1, 1); text(fx + 18, iy + 27, friendInput + "_", 2);
    if (button(fx + side - 80, iy + 18, 72, 32, "ADD")) { addFriend((unsigned int)strtoul(friendInput.c_str(), nullptr, 10)); friendInput.clear(); }
    }
    // modo e botao roxo INICIAR (canto inferior direito)
    if (button(fx, H - 190.f, side, 48, std::string("MODO  /  MAPA: ") + MAPNAMES[sv.map])) screen = S_PLAY;
    const bool h2 = over(fx, H - 132.f, side, 108);
    const float pulse = .5f + .5f * std::sin(t * 3);
    flatBox(fx - 5, H - 137.f, side + 10, 118, .75f, .45f, 1.f, .16f + .2f * pulse);
    gradient(fx, H - 132.f, side, 108, h2 ? Color{205, 135, 255, 255} : Color{172, 88, 250, 255}, h2 ? Color{138, 58, 230, 255} : Color{104, 34, 190, 255});
    flatBox(fx, H - 132.f, side, 4, 1, 1, 1, .45f);
    color(.2f, .05f, .36f); textC(fx + side / 2 + 3, H - 97.f, "INICIAR", 6);
    color(1, 1, 1); textC(fx + side / 2, H - 100.f, "INICIAR", 6);
    if (h2 && pressed[K_LMB]) { screen = S_PLAY; if (uiSound) PlaySound(sndUi); }
    color(1, .5f, .4f); text(230, H - 52.f, status, 1.8f);
    color(.7f, .6f, .92f); text(230, H - 26.f, "ARRASTE PARA GIRAR O PERSONAGEM", 1.3f);
    color(1, 1, 1);
}

static void renderModes(float t) {
    lobbyBackground(t);
    color(1, 1, 1); text(40, 30, "SELECIONE O MODO", 4);
    if (button(W - 360.f, 30, 320, 44, std::string(tr(T_MAP)) + ": " + MAPNAMES[sv.map] + "  >")) sv.map = (sv.map + 1) % NMAPS;
    static const char* SUB[5] = {"MIRE E TESTE AS ARMAS", "COMPRA, BOMBA E RODADAS 4X4", "UMA ARMA NOVA A CADA ELIMINACAO", "JOGUE COM AMIGOS PELO TAILSCALE", "4 KM2, 30 JOGADORES, AVIAO E ZONA"};
    const std::string names[5] = {tr(T_TRAIN), tr(T_RANKED), tr(T_ARMS), tr(T_ROOM), "BATTLE ROYALE"};
    const float gap = 14, cw = (W - 80.f - 4 * gap) / 5, ch = H * .56f, cy = 110;
    int chosen = -1;
    for (int i = 0; i < 5; i++) {
        const float x = 40 + i * (cw + gap); const bool h = over(x, cy, cw, ch); const float up = h ? 8.f : 0.f;
        gradient(x, cy - up, cw, ch, h ? Color{150, 74, 232, 255} : Color{92, 46, 150, 255}, {22, 12, 44, 255});
        flatBox(x, cy - up, cw, 5, .78f, .52f, 1, 1);
        const float ix = x + cw / 2, iy = cy - up + ch * .36f;
        color(1, 1, 1, .9f);
        if (i == 0) { for (int r = 0; r < 3; r++) for (int k = 0; k < 44; k++) { const float a = k * .1428f, rr = 22.f + r * 18; quad(ix + std::cos(a) * rr - 2, iy + std::sin(a) * rr - 2, 4, 4); } disc(ix, iy, 8, 8); }
        else if (i == 1) { disc(ix, iy + 10, 36, 36); quad(ix - 12, iy - 38, 24, 16); line(ix, iy - 38, ix + 30, iy - 58); color(1, .55f, .2f); disc(ix + 34, iy - 60, 7, 7); }
        else if (i == 2) { for (int k = 0; k < 4; k++) quad(ix - 52 + k * 28.f, iy + 34 - k * 22.f, 20, 14 + k * 22.f); }
        else if (i == 4) { for (int k = -10; k <= 10; k++) { const float u = k / 10.f; quad(ix + u * 52 - 3, iy - 48 + u * u * 24, 7, 9); } line(ix - 50, iy - 20, ix, iy + 26); line(ix + 50, iy - 20, ix, iy + 26); line(ix, iy - 46, ix, iy + 26); disc(ix, iy + 30, 8, 8); quad(ix - 6, iy + 38, 12, 20); }
        else { for (int k = -1; k <= 1; k++) { const float s = k ? .8f : 1.f; disc(ix + k * 40, iy - 14 * s, 15 * s, 15 * s); quad(ix + k * 40 - 18 * s, iy + 6, 36 * s, 34 * s); } }
        color(1, 1, 1); textC(ix, cy - up + ch * .68f, names[i], std::min(2.8f, (cw - 20) / std::max(1.f, textW(names[i], 1))));
        color(.82f, .74f, .96f); textC(ix, cy - up + ch * .82f, SUB[i], std::min(1.3f, (cw - 14) / std::max(1.f, textW(SUB[i], 1))));
        if (h && pressed[K_LMB]) chosen = i;
    }
    if (button(40, H - 70.f, 240, 46, tr(T_BACK))) screen = S_MENU;
    if (button(W - 360.f, H - 70.f, 320, 46, "AJUSTES DO TREINO")) screen = S_TRAINOPT;
    if (chosen >= 0 && uiSound) PlaySound(sndUi);
    if (chosen == 0) play(M_TRAIN); else if (chosen == 1) play(M_RANKED); else if (chosen == 2) play(M_ARMS); else if (chosen == 3) screen = S_HUB; else if (chosen == 4) play(M_BR);
    if (screen == S_PLAY && button(W / 2.f - 200, cy + ch + 18, 400, 40, brSquad ? "BR: AMIGOS NO MESMO TIME" : "BR: CADA UM POR SI")) { brSquad = !brSquad; writeExtra(); }
    color(1, 1, 1);
}

static void leaveGallery();
static void renderProfile(float t) {
    lobbyBackground(t);
    const bool mine = viewId == 0;
    const Peer* peer = nullptr;
    for (const auto& p : peersOnline) if (p.card.id == viewId) peer = &p;   // mostra a ultima vez que foi visto
    static Card self; if (mine) self = myCard();
    const Card* c = mine ? &self : peer ? &peer->card : nullptr;
    const unsigned int id = mine ? profileId : viewId;
    const std::string name = mine ? nick : c ? std::string(c->nick) : std::string("JOGADOR");
    flatBox(20, 16, W - 40.f, 208, .07f, .04f, .14f, .9f); flatBox(20, 224, W - 40.f, 3, .66f, .36f, 1, 1);
    drawPhoto(40, 36, 140, mine ? myPhoto : peer ? peer->photo : Texture2D{}, mine ? hasPhoto : c && c->hasPhoto, name);
    drawName(204, 36, name, mine ? myTag : c ? c->tag : 0, 4);
    color(.82f, .76f, .95f); text(204, 84, "ID: " + std::to_string(id), 2);
    if (button(440, 76, 130, 32, "COPIAR ID")) { SetClipboardText(std::to_string(id).c_str()); toast("ID COPIADO"); }
    if (c) {
        int into = 0; const int lv = accLevel(c->accXp, &into);
        color(1, 1, 1); text(204, 120, "NIVEL DA CONTA " + std::to_string(lv) + "/100", 2);
        color(.72f, .66f, .86f); text(204, 164, lv >= 100 ? std::string("NIVEL MAXIMO") : "XP " + std::to_string(into) + "/" + std::to_string(accNeed(lv)), 1.4f);
        accountBar(204, 146, 360, c->accXp);
    }
    if (mine) {
        const std::string info[4] = {"ELIMINACOES  " + std::to_string(st.kills), "VITORIAS  " + std::to_string(st.wins),
            "K/D  " + std::to_string(st.kills * 100 / std::max(1, st.deaths) / 100) + "." + std::to_string(st.kills * 10 / std::max(1, st.deaths) % 10), "RANK  " + std::to_string(sv.rank)};
        color(1, 1, 1); for (int i = 0; i < 4; i++) text(610, 40.f + i * 26, info[i], 1.8f);
        if (button(W - 300.f, 36, 260, 40, "TROCAR FOTO (GALERIA)", true)) screen = S_GALLERY;
        if (!editingProfileNick) { if (button(W - 300.f, 86, 260, 40, "EDITAR NOME")) { if (PHONE) askText(1, "Seu nome", nick == "VOCE" ? "" : nick, 0); else editingProfileNick = true; } }
        else {
            for (char ch : typed) if ((isalnum((unsigned char)ch) || ch == '-' || ch == '_') && nick.size() < 12) nick += (char)toupper((unsigned char)ch);
            if (pressed[K_BACK] && !nick.empty()) nick.pop_back();
            color(.75f, .65f, 1); text(204, 186, "DIGITE O NOME: " + nick + "_", 1.6f);
            if (button(W - 300.f, 86, 260, 40, "SALVAR NOME", true)) { if (nick.empty()) nick = "VOCE"; editingProfileNick = false; writeExtra(); }
        }
        if (donoPC && profileId == ID_DONO && button(W - 300.f, 136, 260, 40, "RESGATAR NIVEL MAX")) { bonusDono(); accXp = accMaxXp(); saveAccount(); toast("BONUS RESGATADO"); }
    } else {
        if (!isFriend(viewId)) { if (button(W - 300.f, 36, 260, 40, "ADICIONAR AMIGO", true)) addFriend(viewId); }
        else if (button(W - 300.f, 36, 260, 40, "REMOVER AMIGO")) { friendIds.erase(std::remove(friendIds.begin(), friendIds.end(), viewId), friendIds.end()); saveProfile(); }
        const bool on = findPeer(viewId) != nullptr;
        if (on) color(.45f, 1, .5f); else color(.6f, .6f, .65f); text(W - 300.f, 96, on ? "ONLINE" : "OFFLINE", 2);
        if (on && peer->card.hosting && button(W - 300.f, 130, 260, 40, "ENTRAR NA SALA", true)) joinFriend(*peer);
    }
    // arsenal inteiro, do mais upado para o menos upado, com a customizacao do dono
    color(1, 1, 1); text(24, 236, "ARSENAL", 2.4f);
    if (!c) { color(.75f, .7f, .85f); text(24, 280, "O PERFIL APARECE QUANDO ESSE JOGADOR ABRIR O JOGO NA SUA REDE OU TAILSCALE", 1.6f); }
    else {
        std::vector<int> order; for (int w = 0; w < NW; w++) order.push_back(w);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return c->xp[a] > c->xp[b]; });
        const float gx = 24, gy = 264, gap = 8, cw = (W - 48.f - 6 * gap) / 7, ch = std::max(60.f, (H - gy - 64 - 3 * gap) / 4);
        for (int n = 0; n < NW; n++) {
            const int w = order[n]; const float x = gx + (n % 7) * (cw + gap), y = gy + (n / 7) * (ch + gap);
            int att[NSLOT]; for (int k = 0; k < NSLOT; k++) att[k] = c->att[w][k];
            int into = 0; const int lv = levelOf(c->xp[w], &into);
            const bool h = mine && over(x, y, cw, ch);
            flatBox(x, y, cw, ch, h ? .26f : .15f, h ? .16f : .11f, h ? .42f : .24f, .97f);
            flatBox(x, y, cw, 2, lv >= 100 ? 1.f : .66f, lv >= 100 ? .75f : .36f, lv >= 100 ? .2f : 1.f, 1);
            color(1, 1, 1); text(x + 7, y + 7, WEAPONS[w].name, 1.4f);
            gunPicture(w, x + 8, y + 22, cw - 16, ch - 44, att, c->camo[w]);
            color(.86f, .76f, 1); text(x + 7, y + ch - 17, "NV " + std::to_string(lv), 1.4f);
            flatBox(x + 62, y + ch - 13, cw - 70, 5, .25f, .2f, .35f, 1);
            flatBox(x + 62, y + ch - 13, lv >= 100 ? cw - 70 : (cw - 70) * into / xpNeed(lv), 5, 1, .72f, .22f, 1);
            color(1, 1, 1);
            if (h && pressed[K_LMB]) { sv.weapon = w; gunView = w; viewYaw = viewPitch = 0; viewZoom = 1; screen = S_ARSENAL; }
        }
    }
    if (button(24, H - 52.f, 220, 40, tr(T_BACK)) || pressed[K_ESC]) { editingProfileNick = false; screen = S_MENU; writeExtra(); }
    if (toastT > 0) { color(.55f, 1, .65f); textC(W / 2.f, H - 40.f, toastText, 1.8f); }
    color(1, 1, 1);
}

// ----- galeria de fotos do computador -----
struct Thumb { std::string path; Texture2D tex; bool tried; };
static std::vector<Thumb> thumbs;
static std::string galDir;
static std::vector<std::string> galFolders, galImages;
static int galPage = 0;
static std::string baseName(const std::string& p) { const size_t c = p.find_last_of("/\\"); return c == std::string::npos ? p : p.substr(c + 1); }
static void clearThumbs() { for (auto& th : thumbs) if (th.tex.id) UnloadTexture(th.tex); thumbs.clear(); }
static void leaveGallery() { clearThumbs(); galDir.clear(); screen = S_PROFILE; }
static void openFolder(const std::string& dir) {
    clearThumbs(); galDir = dir; galPage = 0; galFolders.clear(); galImages.clear();
    if (!DirectoryExists(dir.c_str())) return;
    FilePathList list = LoadDirectoryFiles(dir.c_str());
    for (unsigned int i = 0; i < list.count && i < 3000; i++) {
        const std::string p = list.paths[i], n = baseName(p);
        if (n.empty() || n[0] == '.') continue;
        if (DirectoryExists(p.c_str())) galFolders.push_back(p);
        else if (IsFileExtension(p.c_str(), ".png;.jpg;.jpeg;.bmp;.PNG;.JPG;.JPEG;.BMP")) galImages.push_back(p);
    }
    UnloadDirectoryFiles(list);
    std::sort(galFolders.begin(), galFolders.end()); std::sort(galImages.begin(), galImages.end());
}
static std::string userFolder(const char* a, const char* b) {   // a = nome em ingles, b = em portugues
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    const std::string h = home ? home : ".";
    if (DirectoryExists((h + "/" + a).c_str())) return h + "/" + a;
    if (DirectoryExists((h + "/OneDrive/" + a).c_str())) return h + "/OneDrive/" + a;
    if (DirectoryExists((h + "/OneDrive/" + b).c_str())) return h + "/OneDrive/" + b;
    if (DirectoryExists((h + "/" + b).c_str())) return h + "/" + b;
    return h;
}
// carrega miniaturas so da pagina atual
static void loadThumbs(int first, int count) {
    std::vector<std::pair<std::string, std::string>> jobs; std::vector<int> slots;
    bool decodedOne = false;
    for (int i = first; i < first + count && i < (int)galImages.size(); i++) {
        const std::string& p = galImages[i];
        bool known = false; for (const auto& th : thumbs) if (th.path == p) known = true;
        if (known) continue;
        if (IsFileExtension(p.c_str(), ".jpg;.jpeg;.JPG;.JPEG")) {
#ifdef _WIN32
            const std::string out = dataFile(("striker_mini" + std::to_string(jobs.size()) + ".png").c_str());
            std::remove(out.c_str()); jobs.push_back({p, out}); thumbs.push_back({p, Texture2D{}, false}); slots.push_back((int)thumbs.size() - 1);
            continue;
#endif
        }
        if (decodedOne) continue;
        decodedOne = true;
        Thumb th = {p, Texture2D{}, true};
        Image img = LoadImage(p.c_str());
        if (img.data) { img = squareImage(img, 128); th.tex = LoadTextureFromImage(img); UnloadImage(img); }
        thumbs.push_back(th);
    }
    if (!jobs.empty()) {
        windowsConvert(jobs);
        for (size_t k = 0; k < jobs.size(); k++) {
            Thumb& th = thumbs[slots[k]]; th.tried = true;
            if (!FileExists(jobs[k].second.c_str())) continue;
            Image img = LoadImage(jobs[k].second.c_str());
            if (img.data) { th.tex = LoadTextureFromImage(img); UnloadImage(img); }
            std::remove(jobs[k].second.c_str());
        }
    }
}
static void renderGallery(float t) {
    lobbyBackground(t);
    if (galDir.empty()) openFolder(userFolder("Pictures", "Imagens"));
    color(1, 1, 1); text(30, 22, "GALERIA  -  ESCOLHA SUA FOTO", 3);
    drawPhoto(W - 100.f, 16, 70, myPhoto, hasPhoto, nick);
    if (button(30, 64, 170, 36, "IMAGENS")) openFolder(userFolder("Pictures", "Imagens"));
    if (button(208, 64, 170, 36, "DOWNLOADS")) openFolder(userFolder("Downloads", "Downloads"));
    if (button(386, 64, 220, 36, "AREA DE TRABALHO")) openFolder(userFolder("Desktop", "Desktop"));
    if (button(614, 64, 180, 36, "PASTA DO JOGO")) openFolder(GetWorkingDirectory());
    if (button(802, 64, 180, 36, "PASTA ACIMA")) { const std::string up = GetPrevDirectoryPath(galDir.c_str()); if (!up.empty()) openFolder(up); }
    color(.78f, .7f, .95f); text(30, 112, galDir.size() > 90 ? "..." + galDir.substr(galDir.size() - 87) : galDir, 1.4f);
    const int cols = 6, rows = 3, per = cols * rows;
    const int total = (int)(galFolders.size() + galImages.size()), pages = std::max(1, (total + per - 1) / per);
    if (wheel != 0) galPage -= wheel > 0 ? 1 : -1;
    galPage = std::max(0, std::min(pages - 1, galPage));
    const int start = galPage * per, nf = (int)galFolders.size();
    loadThumbs(std::max(0, start - nf), std::min(per, std::max(0, start + per - nf)));
    const float gap = 12, cw = (W - 60.f - (cols - 1) * gap) / cols, ch = (H - 210.f - (rows - 1) * gap) / rows;
    std::string go, pick;
    for (int i = start; i < start + per && i < total; i++) {
        const float x = 30 + ((i - start) % cols) * (cw + gap), y = 134 + ((i - start) / cols) * (ch + gap);
        const bool folder = i < nf; const std::string& p = folder ? galFolders[i] : galImages[i - nf];
        const bool h = over(x, y, cw, ch);
        flatBox(x, y, cw, ch, h ? .36f : .14f, h ? .2f : .1f, h ? .6f : .23f, .97f);
        const float s = std::min(cw - 16, ch - 34), px = x + (cw - s) / 2, py = y + 8;
        if (folder) { flatBox(px + s * .1f, py + s * .2f, s * .35f, s * .12f, 1, .78f, .3f, 1); flatBox(px + s * .1f, py + s * .3f, s * .8f, s * .52f, .95f, .68f, .22f, 1); }
        else {
            Texture2D tex = {}; for (const auto& th : thumbs) if (th.path == p) tex = th.tex;
            if (tex.id) DrawTexturePro(tex, {0, 0, (float)tex.width, (float)tex.height}, {px, py, s, s}, {0, 0}, 0, WHITE);
            else { color(.7f, .65f, .8f); textC(x + cw / 2, py + s / 2 - 6, "FOTO", 2); }
        }
        std::string label = baseName(p); if (label.size() > 20) label = label.substr(0, 18) + "..";
        color(1, 1, 1); textC(x + cw / 2, y + ch - 20, label, 1.3f);
        if (h && pressed[K_LMB]) { if (folder) go = p; else pick = p; }
    }
    if (total == 0) { color(.8f, .75f, .9f); textC(W / 2.f, H * .45f, "NENHUMA FOTO NESTA PASTA", 2.4f); }
    color(.8f, .72f, 1); textC(W / 2.f, H - 40.f, "OU ARRASTE UMA FOTO PARA A JANELA  /  PAGINA " + std::to_string(galPage + 1) + " DE " + std::to_string(pages), 1.4f);
    if (button(W - 250.f, H - 56.f, 100, 40, "<")) galPage--;
    if (button(W - 140.f, H - 56.f, 100, 40, ">")) galPage++;
    const bool back = button(30, H - 56.f, 200, 40, tr(T_BACK)) || pressed[K_ESC];
    if (toastT > 0) { color(1, .6f, .5f); textC(W / 2.f, H - 66.f, toastText, 1.6f); }
    color(1, 1, 1);
    if (!pick.empty()) { if (setPhotoFrom(pick)) { toast("FOTO ATUALIZADA"); leaveGallery(); } else toast("NAO DEU PARA ABRIR ESSA FOTO (TENTE PNG)"); }
    else if (!go.empty()) openFolder(go);
    else if (back) leaveGallery();
}
#ifdef PLATFORM_ANDROID
static void androidPickPhoto() {
    withActivity([&](JNIEnv* env, jobject act, jclass cls) { jmethodID id = env->GetMethodID(cls, "pickPhoto", "()V"); if (id) env->CallVoidMethod(act, id); });
}
static void androidPhotoPoll() {
    if (!FileExists("striker_escolhida.png")) return;
    if (setPhotoFrom("striker_escolhida.png")) { toast("FOTO ATUALIZADA"); viewId = 0; }
    else toast("NAO DEU PARA ABRIR ESSA FOTO");
    std::remove("striker_escolhida.png");
}
#endif
static void applyText(int field, const std::string& v) {   // o que foi digitado no teclado do celular
    std::string name, digits, ip;
    for (unsigned char c : v) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == ' ') name += c == ' ' ? '_' : (char)std::toupper(c);
        if (std::isdigit(c)) digits += (char)c;
        if (std::isdigit(c) || c == '.') ip += (char)c;
        if (c == ',') ip += '.';
    }
    if (name.size() > 12) name.resize(12);
    if (field == 1 && !name.empty()) { nick = name; writeExtra(); toast("NOME SALVO"); }
    else if (field == 2 && !digits.empty() && digits.size() <= 9) addFriend((unsigned int)strtoul(digits.c_str(), nullptr, 10));
    else if (field == 3 && ip.size() >= 7 && ip.size() <= 15) { ipText = ip; rememberIp(ip); status = "IP SALVO"; }
}
static void textPoll() {
    std::ifstream f("striker_texto.txt"); if (!f) return;
    int field = 0; std::string v; f >> field; f.ignore(1, '\n'); std::getline(f, v); f.close();
    std::remove("striker_texto.txt"); applyText(field, v);
}
static void reloadAll() {   // depois de recuperar o progresso antigo
    loadSave(); loadExtra(); friendIds.clear(); loadProfile(); loadAccount(); loadPhoto(); loadHud();
    std::ifstream f("striker_ip.txt"); std::string last; if (f >> last) ipText = last;
}
static void storageUpdate(float dt) {
    if (!PHONE || (storageT -= dt) > 0) return;
    storageT = storageState ? 10.f : 1.f;
    storageState = syncSave();
    if (storageState == 1) { reloadAll(); toast("PROGRESSO RECUPERADO"); storageState = 2; }
}
static void handleDroppedPhoto() {
    if (!IsFileDropped()) return;
    FilePathList list = LoadDroppedFiles();
    if (list.count && (screen == S_PROFILE || screen == S_GALLERY)) {
        if (setPhotoFrom(list.paths[0])) { toast("FOTO ATUALIZADA"); if (screen == S_GALLERY) leaveGallery(); viewId = 0; }
        else toast("NAO DEU PARA ABRIR ESSA FOTO (TENTE PNG)");
    }
    UnloadDroppedFiles(list);
}

static const char* useLabel() {   // o que o botao USAR faz agora (nullptr = nada)
    const Player& p = m.p[me];
    if (isBR() && brNear >= 0 && !brTaken(brNear)) return "PEGAR";
    if (canPlant(p)) return "PLANTAR";
    if (canDefuse(p)) return "DESARMAR";
    if (healT <= 0 && p.kits > 0 && p.hp < 100) return "CURAR";
    return nullptr;
}
static bool touchVisible(int key) {
    const Player& p = m.p[me];
    if (key == K_ESC) return true;
    const bool br = isBR();
    if (!p.alive) return key == K_LMB || (br && key == 'M');   // assistindo: FOGO troca o jogador
    if (br && brCinematic()) {   // sala de espera, aviao, queda e paraquedas
        if (m.br.wait > 0) return key == ' ' && !isClient;
        if (p.br == 0) return (key == ' ' && m.br.t >= BR_INTRO) || key == 'M';
        return key == 0 || key == 'M' || (key == ' ' && p.br == 1) || (key == 'C' && p.br == 2);
    }
    switch (key) {
    case K_RMB: case 'R': return !p.hold;
    case 'V': return !p.hold;
    case 'E': return useLabel() != nullptr;
    case 'G': return grenades[0] > 0;
    case 'Q': return grenades[1] > 0;
    case 'F': return grenades[2] > 0;
    case '2': return p.slot != 0 || p.weapon2 >= 0;
    case '4': return p.plates > 0 && p.armor < 150;
    case 'M': return br;
    case 'X': return br && p.stim > 0;
    case 'U': return br && p.uav > 0;
    }
    return true;
}
// ---- icones desenhados (sem arquivos de imagem)
static void triI(float ax, float ay, float bx, float by, float cx, float cy) {
    if ((bx - ax) * (cy - ay) - (by - ay) * (cx - ax) > 0) { std::swap(bx, cx); std::swap(by, cy); }
    rlBegin(RL_QUADS); rlVertex2f(ax, ay); rlVertex2f(bx, by); rlVertex2f(cx, cy); rlVertex2f(cx, cy); rlEnd();
}
static void stroke(float ax, float ay, float bx, float by, float w) {
    const float dx = bx - ax, dy = by - ay, d = std::max(.001f, std::hypot(dx, dy)), nx = -dy / d * w / 2, ny = dx / d * w / 2;
    triI(ax + nx, ay + ny, bx + nx, by + ny, bx - nx, by - ny); triI(ax + nx, ay + ny, bx - nx, by - ny, ax - nx, ay - ny);
}
static void arcI(float x, float y, float r, float a0, float a1, float w) {
    for (int i = 0; i < 20; i++) { const float a = a0 + (a1 - a0) * i / 20, b = a0 + (a1 - a0) * (i + 1) / 20; stroke(x + std::cos(a) * r, y + std::sin(a) * r, x + std::cos(b) * r, y + std::sin(b) * r, w); }
}
static void icon(int key, const char* use, float x, float y, float s) {   // s = metade do tamanho do icone
    const float w = std::max(2.f, s * .18f);
    switch (key) {
    case K_LMB:   // tres balas
        for (int i = -1; i <= 1; i++) { const float bx = x + i * s * .55f; quad(bx - s * .2f, y - s * .25f, s * .4f, s * .85f); triI(bx - s * .2f, y - s * .25f, bx, y - s * .85f, bx + s * .2f, y - s * .25f); quad(bx - s * .24f, y + s * .68f, s * .48f, s * .16f); }
        break;
    case K_RMB:   // mira
        arcI(x, y, s * .65f, 0, 6.2832f, w); stroke(x - s, y, x - s * .3f, y, w); stroke(x + s * .3f, y, x + s, y, w); stroke(x, y - s, x, y - s * .3f, w); stroke(x, y + s * .3f, x, y + s, w); break;
    case ' ': for (float o : {-.45f, .25f}) { stroke(x - s * .7f, y + s * (o + .45f), x, y + s * (o - .15f), w * 1.2f); stroke(x, y + s * (o - .15f), x + s * .7f, y + s * (o + .45f), w * 1.2f); } break;
    case 'C': for (float o : {-.55f, .15f}) { stroke(x - s * .7f, y + s * o, x, y + s * (o + .55f), w * 1.2f); stroke(x, y + s * (o + .55f), x + s * .7f, y + s * o, w * 1.2f); } break;
    case 'R':
        arcI(x, y, s * .65f, -.6f, 4.4f, w * 1.1f); triI(x + s * .2f, y - s * .95f, x + s * .2f, y - s * .3f, x + s * .75f, y - s * .5f); break;
    case 'E':
        if (use && !std::strcmp(use, "CURAR")) { quad(x - s * .22f, y - s * .7f, s * .44f, s * 1.4f); quad(x - s * .7f, y - s * .22f, s * 1.4f, s * .44f); }
        else if (use && (!std::strcmp(use, "PLANTAR") || !std::strcmp(use, "DESARMAR"))) { disc(x - s * .1f, y + s * .15f, s * .6f, s * .6f); stroke(x + s * .25f, y - s * .3f, x + s * .65f, y - s * .75f, w); triI(x + s * .5f, y - s * .95f, x + s * .65f, y - s * .6f, x + s * .95f, y - s * .85f); }
        else { stroke(x, y - s * .85f, x, y + s * .1f, w * 1.4f); triI(x - s * .45f, y - s * .1f, x, y + s * .45f, x + s * .45f, y - s * .1f); stroke(x - s * .75f, y + s * .25f, x - s * .75f, y + s * .75f, w); stroke(x - s * .75f, y + s * .75f, x + s * .75f, y + s * .75f, w); stroke(x + s * .75f, y + s * .75f, x + s * .75f, y + s * .25f, w); }
        break;
    case 'V': case '3':   // faca
        triI(x - s * .25f, y + s * .15f, x + s * .85f, y - s * .85f, x + s * .15f, y + s * .45f); stroke(x - s * .45f, y - s * .05f, x + s * .15f, y + s * .55f, w); stroke(x - s * .2f, y + s * .3f, x - s * .7f, y + s * .8f, w * 1.8f); break;
    case 'G': disc(x, y + s * .15f, s * .6f, s * .65f); quad(x - s * .25f, y - s * .75f, s * .5f, s * .3f); arcI(x + s * .45f, y - s * .6f, s * .25f, 0, 6.2832f, w * .7f); break;
    case 'Q': disc(x - s * .42f, y + s * .2f, s * .45f, s * .4f); disc(x + s * .42f, y + s * .2f, s * .45f, s * .4f); disc(x, y - s * .2f, s * .55f, s * .5f); quad(x - s * .42f, y + s * .15f, s * .84f, s * .45f); break;
    case 'F': disc(x, y, s * .3f, s * .3f); for (int i = 0; i < 8; i++) { const float a = i * .7854f, l = i % 2 ? .75f : 1.f; stroke(x + std::cos(a) * s * .45f, y + std::sin(a) * s * .45f, x + std::cos(a) * s * l, y + std::sin(a) * s * l, w); } break;
    case '4':   // placa de colete
        quad(x - s * .65f, y - s * .7f, s * 1.3f, s * .75f); triI(x - s * .65f, y + s * .05f, x, y + s * .85f, x + s * .65f, y + s * .05f); break;
    case K_ESC: quad(x - s * .5f, y - s * .65f, s * .35f, s * 1.3f); quad(x + s * .15f, y - s * .65f, s * .35f, s * 1.3f); break;
    case 'M': for (int i = 0; i < 3; i++) { const float a = x - s * .9f + i * s * .6f, up = i == 1 ? s * .25f : 0.f, dn = i == 1 ? 0.f : s * .25f; stroke(a, y - s * .7f + up, a + s * .6f, y - s * .7f + dn, w * .7f); stroke(a, y + s * .5f + up, a + s * .6f, y + s * .5f + dn, w * .7f); stroke(a, y - s * .7f + up, a, y + s * .5f + up, w * .7f); if (i == 2) stroke(a + s * .6f, y - s * .7f + dn, a + s * .6f, y + s * .5f + dn, w * .7f); } break;
    case 'X': triI(x + s * .25f, y - s * .95f, x - s * .55f, y + s * .15f, x + s * .1f, y + s * .1f); triI(x - s * .25f, y + s * .95f, x + s * .55f, y - s * .15f, x - s * .1f, y - s * .1f); break;
    case 'U': disc(x, y, s * .28f, s * .28f); for (int i = 0; i < 4; i++) { const float ex = x + (i & 1 ? s : -s) * .62f, ey = y + (i & 2 ? s : -s) * .62f; stroke(x, y, ex, ey, w * .8f); arcI(ex, ey, s * .28f, 0, 6.2832f, w * .7f); } break;
    }
}
static std::string fitText(const std::string& t, float width, float& px) {
    px = std::min(px, width / std::max(1.f, textW(t, 1))); px = std::max(px, 1.1f);
    std::string r = t; while (r.size() > 3 && textW(r, px) > width) r.pop_back(); return r;
}
static void touchButton(int b, bool on, float a) {
    const Player& p = m.p[me];
    float x, y; touchPos(b, x, y); const float r = touchR(b); const int key = TB[b].key;
    if (TB[b].hw > 0) {   // armas: retangulo com o nome
        const float hw = touchHW(b);
        const bool sel = key == '3' ? p.hold != 0 : !p.hold && p.slot == key - '1';
        color(0, 0, 0, .5f * a + .15f); quad(x - hw, y - r, hw * 2, r * 2);
        if (sel || on) color(1.f, .72f, .18f, .95f); else color(.7f, .78f, .9f, a);
        quad(x - hw, y - r, hw * 2, 2); quad(x - hw, y + r - 2, hw * 2, 2); quad(x - hw, y - r, 2, r * 2); quad(x + hw - 2, y - r, 2, r * 2);
        const bool knife = optKnives >> optKnifeSkin & 1;
        if (key == '3') { if (knife) icon('3', nullptr, x - hw * .55f, y, r * .62f); float px = 1.7f * hud[b].s; const std::string n = knife ? "FACA" : "MAOS"; textC(knife ? x + hw * .25f : x, y - 6, fitText(n, hw, px), px); return; }
        const int w = key - '1' == p.slot ? p.weapon : p.weapon2;
        float px = 1.8f * hud[b].s; const std::string n = fitText(w >= 0 ? WEAPONS[w].name : "---", hw * 2 - 10, px);
        textC(x, y - 4, n, px); textC(x, y - r + 6, std::string(1, (char)key), 1.2f);
        return;
    }
    color(0, 0, 0, .28f * a); disc(x, y + 3, r + 2, r + 2);
    if (on) color(1.f, .62f, .1f, .85f); else if (key == K_LMB) color(.55f, .12f, .08f, a); else color(.07f, .1f, .16f, a);
    disc(x, y, r, r);
    color(on ? 1.f : .75f, on ? .9f : .83f, on ? .6f : .95f, std::min(1.f, a + .2f)); arcI(x, y, r - 1, 0, 6.2832f, 2);
    const char* use = key == 'E' ? useLabel() : nullptr;
    color(1, 1, 1, std::min(1.f, a + .35f));
    std::string label;
    if (key == 'E') label = use ? use : "USAR";
    else if (key == '4') label = std::to_string((int)p.plates);
    else if (key == 'G') label = std::to_string(grenades[0]);
    else if (key == 'Q') label = std::to_string(grenades[1]);
    else if (key == 'F') label = std::to_string(grenades[2]);
    else if (key == 'X') label = std::to_string((int)p.stim);
    else if (key == 'U') label = std::to_string((int)p.uav);
    if (key == ' ' && isBR() && m.br.wait > 0) label = "COMECAR";
    if (key == ' ' && isBR() && m.br.wait <= 0 && p.br == 1) label = "ABRIR";
    if (key == 'C' && isBR() && p.br == 2) label = "CORTAR";
    if (key == K_LMB && !p.alive) label = "TROCAR";
    icon(key, use, x, label.empty() ? y : y - r * .14f, r * (label.empty() ? .52f : .42f));
    if (!label.empty()) { color(1, 1, 1, std::min(1.f, a + .4f)); textC(x, y + r * .42f, label, std::max(1.1f, r / 30.f)); }
}
static void drawStick(float a) {
    float x, y; touchPos(0, x, y); float r = touchR(0), kx = 0, ky = 0;
    for (const auto& g : touches) if (g.id >= 0 && g.role == -1) { x = g.sx; y = g.sy; kx = stickX; ky = stickY; }
    color(0, 0, 0, .28f * a); disc(x, y, r, r);
    color(.75f, .83f, .95f, a); arcI(x, y, r, 0, 6.2832f, 3);
    triI(x - 9, y - r + 18, x, y - r + 7, x + 9, y - r + 18);
    color(.85f, .9f, 1, std::min(1.f, a + .15f)); disc(x + kx * r * .7f, y + ky * r * .7f, r * .4f, r * .4f);
}
static void drawTouch() {
    const float a = hudAlpha / 10.f;
    if (touchVisible(0)) drawStick(a);
    for (int b = 1; b < NTB; b++) if (touchVisible(TB[b].key)) {
        bool on = false; for (const auto& g : touches) if (g.id >= 0 && g.role == b + 1) on = true;
        if (TB[b].key == K_RMB) on = touchAim;
        touchButton(b, on, a);
    }
    color(1, 1, 1);
}
// ---- EDITOR DE HUD: arrastar, aumentar, diminuir e mudar a transparencia
static int hudSel = -1, hudDrag = -1; static float hudGX = 0, hudGY = 0;
static bool renderHudEditor() {   // devolve false quando o jogador salva e sai
    const float cx = W / 2.f, a = hudAlpha / 10.f, ty = H * .29f;
    color(.09f, .12f, .17f); quad(0, 0, (float)W, (float)H);
    color(1, 1, 1, .05f); for (int x = 0; x < W; x += 80) quad((float)x, 0, 1, (float)H); for (int y = 0; y < H; y += 80) quad(0, (float)y, (float)W, 1);
    color(1, .75f, .25f); textC(cx, ty - 66, "EDITAR HUD: ARRASTE OS BOTOES", 2.6f);
    color(.8f, .85f, .9f); textC(cx, ty - 34, hudSel >= 0 ? std::string("SELECIONADO: ") + TB[hudSel].name + "   TAMANHO " + std::to_string((int)std::lround(hud[hudSel].s * 100)) + "%" : std::string("TOQUE EM UM BOTAO PARA MUDAR O TAMANHO"), 1.7f);
    drawStick(a);
    for (int b = 1; b < NTB; b++) touchButton(b, false, a);
    if (hudSel >= 0) { float x, y; touchPos(hudSel, x, y); const float r = touchR(hudSel), w = TB[hudSel].hw > 0 ? touchHW(hudSel) : r; color(.3f, 1, .45f);
        quad(x - w - 5, y - r - 5, w * 2 + 10, 3); quad(x - w - 5, y + r + 2, w * 2 + 10, 3); quad(x - w - 5, y - r - 5, 3, r * 2 + 10); quad(x + w + 2, y - r - 5, 3, r * 2 + 10); }
    bool stay = true, used = false;
    auto btn = [&](float x, float y, float w, const std::string& label, bool sel) {
        if (mouseX >= x && mouseX <= x + w && mouseY >= y && mouseY <= y + 50) used = true;
        return button(x, y, w, 50, label, sel);
    };
    if (btn(cx - 310, ty, 200, "MENOR  -", false) && hudSel >= 0) hud[hudSel].s = std::max(.6f, hud[hudSel].s - .1f);
    if (btn(cx - 100, ty, 200, "MAIOR  +", false) && hudSel >= 0) hud[hudSel].s = std::min(1.8f, hud[hudSel].s + .1f);
    if (btn(cx + 110, ty, 200, "VISIBILIDADE " + std::to_string(hudAlpha * 10) + "%", false)) hudAlpha = hudAlpha >= 10 ? 2 : hudAlpha + 2;
    if (btn(cx - 205, ty + 60, 200, "VOLTAR PADRAO", false)) { for (auto& h : hud) h = HudAdj(); hudAlpha = 6; hudSel = -1; }
    if (btn(cx + 5, ty + 60, 200, "SALVAR E SAIR", true) || pressed[K_ESC]) { saveHud(); stay = false; hudSel = hudDrag = -1; }
    if (stay && pressed[K_LMB] && !used) {
        hudDrag = -1;
        for (int b = 0; b < NTB; b++) if (touchHit(b, (float)mouseX, (float)mouseY)) { float x, y; touchPos(b, x, y); hudSel = hudDrag = b; hudGX = mouseX - x; hudGY = mouseY - y; break; }
    }
    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) hudDrag = -1;
    else if (hudDrag >= 0) {
        float x, y; touchPos(hudDrag, x, y);
        const float nx = std::max(touchR(hudDrag), std::min(W - touchR(hudDrag), mouseX - hudGX)), ny = std::max(touchR(hudDrag), std::min(H - touchR(hudDrag), mouseY - hudGY));
        hud[hudDrag].dx += nx - x; hud[hudDrag].dy += ny - y;
    }
    color(1, 1, 1);
    return stay;
}
static void renderMenu(float t) {
    clearScreen(.035f, .052f, .075f);
    begin2D();
    if (screen == S_MENU) { renderLobby(t); return; }
    if (screen == S_PLAY) { renderModes(t); return; }
    if (screen == S_PROFILE) { renderProfile(t); return; }
#ifdef PLATFORM_ANDROID
    if (screen == S_GALLERY) { androidPickPhoto(); screen = S_PROFILE; renderProfile(t); return; }
#endif
    if (screen == S_GALLERY) { renderGallery(t); return; }
    drawMenuAtmosphere(t);
    if (screen == S_ARSENAL) { renderArsenal(); return; }
    if (screen == S_CLOSET) { renderCosmeticScreen(true); return; }
    if (screen == S_CLOTHSHOP) { renderCosmeticScreen(false); return; }
    if (screen == S_KNIVES) { renderKnives(); return; }
    if (screen == S_OPTIONS) { renderOptions(); return; }
    if (screen == S_HUD) { if (!renderHudEditor()) screen = S_SETTINGS; return; }
    if (screen == S_STATS) { renderStats(); return; }
    if (screen == S_ACH) { renderAchievements(); return; }
    if (screen == S_CONTROLS) { renderControls(); return; }
    if (screen == S_TRAINOPT) { renderTrainOptions(); return; }
    color(.025f, .04f, .06f, .62f); quad(W * .51f, 112, W * .46f, H - 150.f);
    color(1.f, .42f, .12f, .8f); quad(W * .51f, 112, 3, H - 150.f);
    color(.84f, .89f, .94f, .8f); text(W * .54f, 132, "OPERADOR  /  LOADOUT", 2);
    color(.45f, .55f, .65f, .75f); text(W * .54f, 158, WEAPONS[sv.weapon].name, 1.8f);
    preview(t);
    color(1, .6f, .15f); text(40, 26, "PROJECT STRIKER", 5);
    color(1, 1, 1); text(42, 68, touchUI ? "MOBILE 0.1  /  TACTICAL FPS" : "VERSAO 1.3  /  TACTICAL FPS", 2);
    color(.12f, .16f, .21f, .82f); quad(W-224, 20, 184, 56);
    color(1.f, .43f, .13f, .9f); quad(W-224, 20, 3, 56);
    drawRubyIcon(W-190,48,22); color(1,1,1); text(W-165,39,std::to_string(sv.rubyCoins),2.6f);
    color(.7f, .7f, .7f); text(40, 92, COUNTRIES[sv.country].name, 2);
    float x = 40, y = 120;
    auto item = [&](const std::string& s, bool sel = false) { bool r = button(x, y, 420, 46, s, sel); y += 56; return r; };
    if (screen == S_HUB) {
        if (item("MEU PERFIL")) { viewId = 0; screen = S_PROFILE; }
        else if (item(L("CRIAR SERVIDOR", "CREAR SERVIDOR", "CREATE SERVER"), true)) {
            auto ips = tailscaleIps("tailscale ip -4"); myIp = ips.empty() ? "" : ips[0]; screen = S_CREATE;
        } else if (item(L("ENTRAR EM SERVIDOR", "ENTRAR AL SERVIDOR", "JOIN SERVER"))) { screen = S_JOIN; status.clear(); scanStart(); }
        else if (item(tr(T_BACK))) screen = S_PLAY;
    } else if (screen == S_CREATE) {
        stepper(x, y, tr(T_ROUNDS), sv.rounds, 2, 30, 1); y += 56;
        stepper(x, y, tr(T_PLAYERS), sv.maxPlayers, 2, 8, 1); y += 56;
        if (item(std::string(tr(T_MAP)) + ": " + MAPNAMES[sv.map])) sv.map = (sv.map + 1) % NMAPS;
        else if (item(std::string(L("SEU TIME: ", "TU EQUIPO: ", "YOUR TEAM: ")) + (sv.roomTeam ? L("LARANJA", "NARANJA", "ORANGE") : L("AZUL", "AZUL", "BLUE")))) sv.roomTeam = !sv.roomTeam;
        else if (item(tr(T_CREATE), true)) play(M_ROOM);
        else if (item(tr(T_BACK))) screen = S_HUB;
        color(.7f, .9f, 1); text(x, y + 6, myIp.empty() ? std::string(L("TAILSCALE NAO ENCONTRADO", "TAILSCALE NO ENCONTRADO", "TAILSCALE NOT FOUND")) : "SEU IP TAILSCALE: " + myIp, 2);
    } else if (screen == S_JOIN) {
        auto join = [&](const std::string& ip) { joinServer(ip); };
        color(1, 1, 1); text(x, y, std::string(L("SERVIDORES ENCONTRADOS", "SERVIDORES ENCONTRADOS", "SERVERS FOUND")) + ": " + std::to_string(servers.size()), 2); y += 24;
        for (size_t i = 0; i < servers.size() && i < 4; i++) {
            const Info& in = servers[i].info;
            bool full = in.players >= in.maxP;
            std::string lab = std::string(in.map >= 0 && in.map < NMAPS ? MAPNAMES[in.map] : "BATTLE ROYALE") + "  " + std::to_string(in.players) + "/" + std::to_string(in.maxP) + (full ? "  [LOTADO]" : "  [DISPONIVEL]") + "  R " + std::to_string(in.round) + "/" + std::to_string(in.rounds) + "  " + COUNTRIES[in.country].name + "  " + servers[i].ip;
            std::string ip = servers[i].ip; bool same = in.country == sv.country;
            if (item(lab, full)) { if (full) status = "SERVIDOR LOTADO"; else if (same) join(ip); else status = "SERVIDOR DE OUTRO PAIS: MUDE NAS CONFIGURACOES"; }
        }
        if (screen != S_JOIN) return;
        if (item(std::string(L("SEU TIME: ", "TU EQUIPO: ", "YOUR TEAM: ")) + (sv.roomTeam ? L("LARANJA", "NARANJA", "ORANGE") : L("AZUL", "AZUL", "BLUE")))) sv.roomTeam = !sv.roomTeam;
        else if (item(L("ATUALIZAR LISTA", "ACTUALIZAR LISTA", "REFRESH"))) scanStart();
        if (PHONE) { if (item("IP: " + ipText + "  (TOQUE PARA DIGITAR)")) askText(3, "IP do servidor", ipText == "127.0.0.1" ? "" : ipText, 2); }
        else {
        color(1, 1, 1); text(x, y + 8, "IP: " + ipText + "_", 2.5f); y += 40;
        for (char c : typed) if ((isdigit((unsigned char)c) || c == '.') && ipText.size() < 15) ipText += c;
        if (pressed[K_BACK] && !ipText.empty()) ipText.pop_back();
        }
        if (item(std::string(tr(T_JOIN)) + " (IP)", true)) join(ipText);
        else if (item(tr(T_BACK))) screen = S_HUB;
    } else if (screen == S_SETTINGS) {
        static const char* Q[4] = {"BAIXO", "MEDIO", "ALTO", "ULTRA"};
        if (item(std::string(tr(T_GRAPHICS)) + ": " + Q[sv.quality])) sv.quality = (sv.quality + 1) % 4;
        else if (item(std::string(tr(T_COUNTRY)) + ": " + COUNTRIES[sv.country].name)) sv.country = (sv.country + 1) % NCOUNTRY;
        int s = (int)std::lround(sv.sens * 10), f = (int)sv.fov;
        stepper(x, y, tr(T_SENS), s, 2, 40, 1); y += 56;
        stepper(x, y, tr(T_FOV), f, 60, 110, 5); y += 56;
        sv.sens = s / 10.f; sv.fov = (float)f;
        if (item(std::string("AUDIO: ") + (sv.audio ? "ON" : "OFF"))) sv.audio = !sv.audio;
        else if (item("MAIS OPCOES (MIRA, BOTS...)")) screen = S_OPTIONS;
        else if (item(std::string("ETIQUETA DE JOGADOR: ") + (myTag == TAG_DEV ? "DEV" : myTag == TAG_TESTER ? "TESTER" : "NENHUMA"))) {
            int next = myTag; do next = (next + 1) % 3; while (next != TAG_NONE && !tagAllowed(profileId, next));
            if (next == myTag) toast("SEU ID NAO TEM ETIQUETA LIBERADA"); else { myTag = next; saveAccount(); }
        }
        else if (item(tr(T_BACK))) { screen = S_MENU; writeSave(); }
        if (screen == S_SETTINGS && touchUI && button(W - 380.f, H * .45f, 340, 60, "EDITAR HUD (BOTOES)", true)) screen = S_HUD;
    }
    color(1, .4f, .3f); text(40, H - 70.f, status, 2);
    if (screen == S_SETTINGS) {
        if (myTag) { color(.8f, .85f, .9f); text(480, H - 70.f, "SEU NOME:", 2); drawName(600, H - 70.f, nick, myTag, 2); }
        if (toastT > 0) { color(.55f, 1, .65f); text(40, H - 44.f, toastText, 1.8f); }
    }
    static const char* TIPS[] = {"DICA: PELAS COSTAS A FACA ELIMINA NA HORA", "DICA: A FUMACA BLOQUEIA A VISAO DOS BOTS", "DICA: RECARREGAR COM BALA NA CAMARA DA +1", "DICA: MIRE NA CABECA: DANO 1.8X",
        "DICA: DESLIZE ATIRANDO PARA DIFICULTAR A MIRA INIMIGA", "DICA: FUZIS ATRAVESSAM CAIXAS COM METADE DO DANO", "DICA: SEGURE G PARA VER ONDE A GRANADA VAI CAIR", "DICA: PEGUE MUNICAO DE QUEM CAIR"};
    color(.6f, .75f, .9f); text(W * .54f, H - 24.f, TIPS[(int)(t / 6) % 8], 1.4f);
}
static int simSteps(float frame) { return std::max(1, (int)std::ceil(frame * 30.f - .001f)); }
int main(int argc, char** argv) {
#ifdef _WIN32
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
#ifdef PLATFORM_ANDROID
    { const char* dir = GetAndroidApp()->activity->internalDataPath; if (dir && chdir(dir) == 0) setenv("HOME", dir, 1); }   // onde o app pode gravar
#endif
    srand((unsigned)time(nullptr)); storageState = syncSave(); if (storageState == 1) storageState = 2;
    loadSave(); loadExtra(); loadProfile(); loadAccount(); loadHud();
    { std::ifstream f("striker_ip.txt"); std::string last; if (f >> last) ipText = last; }
    touchUI = optTouch != 0;
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--mobile")) touchUI = true;
#ifdef PLATFORM_ANDROID
    touchUI = true; if (!std::ifstream("striker_extra.txt")) sv.quality = 1;
#endif
    SetTraceLogLevel(LOG_WARNING);
#ifndef PLATFORM_ANDROID
    SetConfigFlags(FLAG_WINDOW_RESIZABLE); // MSAA desligado para reduzir custo de GPU
#endif
    InitWindow(W, H, "Project Striker 1.3");
    if (!IsWindowReady()) { fprintf(stderr, "Nao foi possivel abrir a janela\n"); return 1; }
    SetExitKey(KEY_NULL);   // Esc e usado para pausar
    geoInit();
    InitAudioDevice(); loadPhoto(); cardOpen();
    sndShot = makeSound(0.12f, 90, 0.8f, 0.5f); sndEnemy = makeSound(0.14f, 70, 0.75f, 0.35f);
    {   // fuzil, submetralhadora, escopeta, sniper, LMG, pistola, silenciado
        static const float P[NGUNSND][5] = {{.42f,105,1.0f,.55f,.62f}, {.30f,135,.9f,.40f,.55f}, {.60f,70,1.1f,.85f,.80f}, {.85f,62,1.2f,1.0f,.82f},
            {.45f,88,.95f,.65f,.68f}, {.30f,150,1.0f,.35f,.52f}, {.20f,190,.35f,.12f,.30f}};
        for (int i = 0; i < NGUNSND; i++) { sndGun[i][0] = makeGunSound(P[i][0], P[i][1], P[i][2], P[i][3], P[i][4]); for (int v = 1; v < NVOICE; v++) if (sndGun[i][0].stream.buffer) sndGun[i][v] = LoadSoundAlias(sndGun[i][0]); }   // PC sem som nao trava
    }
    sndSlide = makeWhoosh(.75f, .09f, .75f); sndArmorHit = makeSound(0.07f, 2900, 0.25f, 0.4f); sndKill = makeGunSound(.22f, 240, .5f, .1f, .7f); sndDry = makeSound(0.03f, 1800, 0.5f, 0.3f);
    sndStep = makeSound(0.07f, 110, 0.55f, 0.22f); sndReload = makeSound(0.09f, 700, 0.6f, 0.35f);
    sndBeep = makeSound(0.08f, 1900, 0.0f, 0.3f); sndBoom = makeSound(0.9f, 45, 0.7f, 0.9f); sndHead = makeSound(0.3f, 1250, 0.05f, 0.6f); sndHit = makeSound(0.06f, 1400, 0.1f, 0.4f); sndBreak = makeSound(0.35f, 2200, 0.35f, 0.6f);
    sndUi = makeSound(0.04f, 900, 0.05f, 0.22f); sndDing = makeSound(0.18f, 1568, 0.0f, 0.3f); sndJingle = makeSound(0.45f, 1046, 0.0f, 0.3f); sndHeart = makeSound(0.16f, 55, 0.05f, 0.9f); sndKnife = makeSound(0.12f, 320, 0.7f, 0.3f);
    sndVelcro = makeWhoosh(.28f, .7f, .5f); sndPlate = makeSound(0.13f, 420, 0.45f, 0.65f);
    SetMasterVolume(cfg.volume / 10.f); checkDay();
    // teste automatico: --teste menu|jogo arquivo.ppm
    bool test = argc == 4 && !strcmp(argv[1], "--teste"); int frame = 0;
    if (test && !strcmp(argv[2], "jogo")) play(M_TRAIN);
    if (test && !strcmp(argv[2], "loja")) play(M_RANKED);
    if (test && !strncmp(argv[2], "fp", 2)) {
        sv.weapon = atoi(argv[2] + 2) % NW; sv.quality = 3; sv.att[sv.weapon][SL_SIGHT] = 0; play(M_TRAIN);
        for (int i = 1; i < MAXP; i++) m.p[i].active = 0;
        m.p[0].x = 4.5f * CELL; m.p[0].z = 6.4f * CELL; m.p[0].yaw = .55f; m.p[0].pitch = .05f;
    }
    if (test && (!strncmp(argv[2], "ads", 3) || !strcmp(argv[2], "kit"))) {
        sv.weapon = 0; sv.quality = 3; if (argv[2][0] == 'a') sv.att[0][SL_SIGHT] = atoi(argv[2] + 3); play(M_TRAIN);
        for (int i = 1; i < MAXP; i++) m.p[i].active = 0;
        m.p[0].x = 4.5f * CELL; m.p[0].z = 6.4f * CELL; m.p[0].yaw = .55f; m.p[0].pitch = .05f;
    }
    if (test && (!strncmp(argv[2], "mapa", 4) || !strcmp(argv[2], "head"))) {
        sv.map = argv[2][0] == 'm' ? atoi(argv[2] + 4) % NMAPS : 0; sv.quality = 3; play(M_TRAIN);
        for (int i = 1; i < MAXP; i++) m.p[i].active = 0;
        m.p[0].x = 4.5f * CELL; m.p[0].z = 6.4f * CELL; m.p[0].yaw = .55f; m.p[0].pitch = .08f;
    }
    if (test && !strncmp(argv[2], "br", 2)) { sv.quality = 2; play(M_BR); }
    if (test && !strcmp(argv[2], "arsenal")) screen = S_ARSENAL;
    if (test && !strncmp(argv[2], "arma", 4)) { screen = S_ARSENAL; gunView = atoi(argv[2] + 4); }
    float t = 0; int fps = 0;
    while (running && !WindowShouldClose()) {
        const float real = std::min(0.25f, GetFrameTime()), dt = std::min(0.05f, real); t += dt;
        if (fps != 60) SetTargetFPS(fps = 60);
        memset(pressed, 0, sizeof pressed);
        if (IsKeyPressed(KEY_F11)) ToggleFullscreen();
        uiSound = sv.audio != 0;
        const bool shop = screen == S_GAME && m.buy && m.freeze > 0 && !shopClosed && m.p[me].alive && !paused && (!isClient || joined);
        if (m.freeze <= 0) shopClosed = false;
        pollInput(screen == S_GAME && !paused && !shop && m.winner < 0 && !test);
        if (screen == S_JOIN) scanUpdate(dt);
        cardUpdate(dt, screen != S_GAME);   // amigos: responde sempre, pergunta so no menu
        if (screen != S_GAME) toastT -= dt;
        handleDroppedPhoto();
        textPoll();
        if (screen != S_GAME) storageUpdate(dt);
#ifdef PLATFORM_ANDROID
        androidPhotoPoll();
#endif
        BeginDrawing();
        if (screen == S_GAME) {
            if (pressed[K_ESC]) paused = !paused;
            netUpdate(real);
            if (!isClient && m.mode == M_BR && m.br.wait > 0 && !paused && (IsKeyPressed(KEY_ENTER) || (touchUI && pressed[' ']))) m.br.wait = 0;
            processRubyReward();
            // na sala de espera: se outro jogador abriu uma sala antes, todo mundo vai para a mesma
            if (!isClient && m.mode == M_BR && m.br.wait > 0) {
                scanUpdate(dt);
                int humans = 0; for (const auto& q : m.p) if (q.active && !q.bot) humans++;
                if (humans <= 1) for (const auto& sr : servers) {
                    const Info& in = sr.info;
                    if (in.map != 99 || in.wait < 0 || in.host == profileId || in.country != sv.country || in.players >= in.maxP) continue;
                    if (sock == INVALID_SOCKET || in.wait == 0 || in.players > 1 || in.host < profileId) { joinServer(sr.ip); break; }
                }
            }
            if (isClient && netSilence > 6) { goMenu(); status = "SEM RESPOSTA DO SERVIDOR (MESMO PAIS? FIREWALL?)"; EndDrawing(); continue; }
            // delta time: PC lento roda a simulacao em varios passos curtos, e o jogo anda na velocidade certa
            {
                bool hit[K_COUNT]; memcpy(hit, pressed, sizeof hit);
                const int mdx = mouseDX, mdy = mouseDY; const float wh = wheel;
                const int steps = simSteps(real); const float h = real / steps;
                for (int k = 0; k < steps; k++) {
                    if (!isClient || joined) {
                        updateLocal(h, !paused && !shop);
                        lastHead -= h; watchMatch(h); updateWorldFx(h);
                        if ((playAcc += h) >= 1) { playAcc -= 1; st.seconds++; }
                    }
                    if (!isClient && !(paused && (sock == INVALID_SOCKET || (m.mode == M_BR && activeHumans() <= 1)))) { updateBots(h); updateRules(h); }
                    memset(pressed, 0, sizeof pressed); mouseDX = mouseDY = 0; wheel = 0;   // cada clique vale uma vez
                }
                memcpy(pressed, hit, sizeof hit); mouseDX = mdx; mouseDY = mdy; wheel = wh;
            }
            if (!isClient || joined) checkAch();
            if (test && !strcmp(argv[2], "head")) headT = 1.0f;
            if (test && !strncmp(argv[2], "ads", 3)) ads = 1;
            if (test && !strcmp(argv[2], "kit")) healT = 1.2f;
            renderGame();
            if (touchUI && !paused && !shop && m.winner < 0) drawTouch();
            float cx = W / 2.f;
            if (isClient && !joined) { color(1, 1, 1); textC(cx, H / 2.f, "CONECTANDO...", 3); }
            else if (m.winner >= 0) {
                color(0, 0, 0, .7f); quad(0, 0, (float)W, (float)H); color(1, .7f, .2f);
                if (isBR()) {
                    const bool won = m.winner == 100 + m.p[me].team;
                    textC(cx, H * .3f, won ? "VITORIA!" : "FIM DE JOGO", 7);
                    color(1, .8f, .25f); textC(cx, H * .43f, won ? "#1  CAMPEAO DA ILHA  +500 RUBY" : "VOCE FICOU EM #" + std::to_string(brPlace > 0 ? brPlace : 2), 2.6f);
                } else textC(cx, H * .3f, m.winner == 2 ? "EMPATE" : tr(m.winner == m.p[me].team ? T_WIN : T_LOSE), 7);
                color(1, 1, 1); textC(cx, H * .53f, "K " + std::to_string(m.p[me].kills) + "   D " + std::to_string(m.p[me].deaths) + "   PRECISAO " + std::to_string(st.hits * 100 / std::max(1, st.shots)) + "% (GERAL)", 2.2f);
                if (m.winner == m.p[me].team && (m.mode == M_RANKED || m.mode == M_ROOM)) { drawRubyIcon(cx-42,H*.43f,24); color(1,.75f,.82f); textC(cx+24,H*.43f,"+250",3); }
                if (button(cx - 210, H * .6f, 420, 50, tr(T_MENU))) goMenu();
            } else if (shop) {
                renderShop();
                if (shopClosed && sock == INVALID_SOCKET) m.freeze = std::min(m.freeze, 1.f);
            } else if (paused) {
                color(0, 0, 0, .6f); quad(0, 0, (float)W, (float)H);
                color(1, 1, 1); textC(cx, H * .4f - 50, "SENSIBILIDADE " + std::to_string((int)std::lround(sv.sens * 10)), 2.2f);
                if (button(cx - 210, H * .4f - 60, 50, 36, "-")) sv.sens = std::max(.2f, sv.sens - .1f);
                if (button(cx + 160, H * .4f - 60, 50, 36, "+")) sv.sens = std::min(4.f, sv.sens + .1f);
                if (!PHONE && button(cx - 210, H * .4f + 124, 420, 50, "TELA CHEIA")) ToggleFullscreen();
                if (button(cx - 210, H * .4f, 420, 50, tr(T_RESUME))) paused = false;
                else if (button(cx - 210, H * .4f + 62, 420, 50, tr(T_MENU))) goMenu();
            }
        } else renderMenu(t);
        rlDrawRenderBatchActive();
        if (test && ++frame == 30) { Image img = LoadImageFromScreen(); ExportImage(img, argv[3]); UnloadImage(img); running = false; }
        EndDrawing();
    }
    netClose(); if (scanSock != INVALID_SOCKET) closesocket(scanSock);
    if (!test) { writeSave(); writeExtra(); saveProfile(); syncSave(); }
    for (int i = 0; i < NGUNSND; i++) { for (int v = 1; v < NVOICE; v++) UnloadSoundAlias(sndGun[i][v]); UnloadSound(sndGun[i][0]); }
    UnloadSound(sndSlide); UnloadSound(sndArmorHit); UnloadSound(sndKill); UnloadSound(sndDry);
    UnloadSound(sndShot); UnloadSound(sndEnemy); UnloadSound(sndStep); UnloadSound(sndReload); UnloadSound(sndBeep); UnloadSound(sndBoom); UnloadSound(sndHead); UnloadSound(sndHit); UnloadSound(sndBreak); CloseAudioDevice(); CloseWindow();
    return 0;
}