// wasd_analog.dll - mod nativo do VODKA (0.7.x) para teclado analogico Akko TAC75 HE.
//
// Todas as teclas que o VODKA usa em controles ANALOGICOS do bindings.ini
// (MoveUp/Down/Left/Right, LookUp/Down/Left/Right, LT, RT, AircraftPitchForward/Back)
// ganham controle de pressao real do teclado. As teclas ligadas a BOTOES
// (A, B, X, Y, LB, RB, D-pad, ...) continuam somente botao (digital, como sempre).
// Os binds sao lidos do mesmo bindings.ini que o VODKA usa (releitura a cada 0,5 s,
// entao mudou no F10 -> Controls, o mod acompanha).
//
// O VODKA ja decide o contexto (a pe: stick esquerdo; dirigindo: RT = gas,
// LT = freio, stick X = volante; aeronave: gatilhos/pitch). O mod le a
// profundidade real das teclas pelo stream HID (protocolo RongYuan, board 2782)
// e multiplica essas saidas do pad pelo quanto a tecla esta pressionada.
//
// Instalacao: copiar wasd_analog.dll para <pasta do vodka.exe>\mods\.
// Compilar: build.bat (Zig cc, x86_64-windows-gnu; sem dependencia de runtime).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

#pragma comment(lib, "hid.lib")
#pragma comment(lib, "setupapi.lib")

namespace {

constexpr USHORT kVID = 0x3151;
constexpr USHORT kPID = 0x502D;
constexpr DWORD kBoardTac75 = 2782;
// Maior raw observado no TAC75 HE (11.619 amostras, todos os slots): 700. O sensor
// satura em 700, entao 700 = tecla no fundo = 100%.
constexpr unsigned kFullRaw = 700;
// Curso minimo para considerar a tecla tocada (abaixo disso e ruido/repouso).
constexpr int kTouchRaw = 8;
// Amostras seguidas acima de kTouchRaw para confirmar o toque: o sensor manda
// uma amostra isolada (~24) e volta a 0 no inicio de algumas pressoes (bounce).
constexpr int kDownSamples = 3;
// Depois que a tecla solta, o VODKA ainda pode entregar o estado digital antigo
// por ate um poll (8 ms). Nesse intervalo a saida e multiplicada por 0 para nao
// sair um pulso em forca total.
constexpr DWORD kStaleMs = 20;

HINSTANCE g_hinst = nullptr;
std::atomic<int> g_logged(0);

void Log(const char* fmt, ...) {
  if (g_logged.fetch_add(1) >= 32) return;
  wchar_t path[MAX_PATH];
  DWORD n = GetModuleFileNameW(g_hinst, path, MAX_PATH);
  if (!n || n >= MAX_PATH - 20) return;
  wchar_t* dot = path + n;
  while (dot > path && *dot != L'.' && *dot != L'\\') --dot;
  if (*dot == L'.') wcscpy(dot, L".log"); else wcscpy(path + n, L".log");
  FILE* f = _wfopen(path, L"a");
  if (!f) return;
  fprintf(f, "[wasd_analog] ");
  va_list ap;
  va_start(ap, fmt);
  vfprintf(f, fmt, ap);
  va_end(ap);
  fprintf(f, "\n");
  fclose(f);
}

// ---- Tabelas de teclas: VK do Windows <-> HID usage do teclado ---------------

bool IsModifierVk(int vk) {
  return vk == 0x10 || vk == 0x11 || vk == 0x12 || (vk >= 0xA0 && vk <= 0xA5);
}

bool IsKeyboardVk(int vk) {
  if (vk < 8 || vk >= 255) return false;
  if (vk == 0x0E || vk == 0x0F) return false; // WheelUp/WheelDown (pseudo VKs do VODKA)
  return true;
}

// Usages HID (pagina 7) que correspondem a um VK. Ate duas: Shift/Ctrl/Alt
// genericos valem pelos dois lados.
void VkUsages(int vk, BYTE* u1, BYTE* u2) {
  *u1 = *u2 = 0;
  if (vk >= 'A' && vk <= 'Z') { *u1 = (BYTE)(0x04 + (vk - 'A')); return; }
  if (vk >= '1' && vk <= '9') { *u1 = (BYTE)(0x1E + (vk - '1')); return; }
  if (vk == '0') { *u1 = 0x27; return; }
  if (vk >= 0x70 && vk <= 0x7B) { *u1 = (BYTE)(0x3A + (vk - 0x70)); return; } // F1..F12
  if (vk >= 0x60 && vk <= 0x69) { // Num0..Num9
    int d = vk - 0x60;
    *u1 = d == 0 ? 0x62 : (BYTE)(0x58 + d);
    return;
  }
  switch (vk) {
    case 0x10: *u1 = 0xE1; *u2 = 0xE5; return; // Shift
    case 0x11: *u1 = 0xE0; *u2 = 0xE4; return; // Ctrl
    case 0x12: *u1 = 0xE2; *u2 = 0xE6; return; // Alt
    case 0xA0: *u1 = 0xE1; return;
    case 0xA1: *u1 = 0xE5; return;
    case 0xA2: *u1 = 0xE0; return;
    case 0xA3: *u1 = 0xE4; return;
    case 0xA4: *u1 = 0xE2; return;
    case 0xA5: *u1 = 0xE6; return;
    case 0x08: *u1 = 0x2A; return; // Backspace
    case 0x09: *u1 = 0x2B; return; // Tab
    case 0x0D: *u1 = 0x28; return; // Enter
    case 0x1B: *u1 = 0x29; return; // Esc
    case 0x20: *u1 = 0x2C; return; // Space
    case 0x14: *u1 = 0x39; return; // CapsLock
    case 0x2D: *u1 = 0x49; return; // Insert
    case 0x24: *u1 = 0x4A; return; // Home
    case 0x21: *u1 = 0x4B; return; // PageUp
    case 0x2E: *u1 = 0x4C; return; // Delete
    case 0x23: *u1 = 0x4D; return; // End
    case 0x22: *u1 = 0x4E; return; // PageDown
    case 0x27: *u1 = 0x4F; return; // Right
    case 0x25: *u1 = 0x50; return; // Left
    case 0x28: *u1 = 0x51; return; // Down
    case 0x26: *u1 = 0x52; return; // Up
    case 0xBA: *u1 = 0x33; return; // ;
    case 0xBB: *u1 = 0x2E; return; // =
    case 0xBC: *u1 = 0x36; return; // ,
    case 0xBD: *u1 = 0x2D; return; // -
    case 0xBE: *u1 = 0x37; return; // .
    case 0xBF: *u1 = 0x38; return; // /
    case 0xC0: *u1 = 0x35; return; // `
    case 0xDB: *u1 = 0x2F; return; // [
    case 0xDC: *u1 = 0x31; return; // backslash
    case 0xDD: *u1 = 0x30; return; // ]
    case 0xDE: *u1 = 0x34; return; // '
  }
}

BYTE g_vkU1[256], g_vkU2[256];

void FillVkTables() {
  for (int vk = 0; vk < 256; ++vk) VkUsages(vk, &g_vkU1[vk], &g_vkU2[vk]);
}

// Mesmos nomes aceitos pelo VODKA no bindings.ini (mnk.rs::key).
int ParseKeyName(const char* raw) {
  char buf[40];
  size_t n = 0;
  const char* s = raw;
  while (*s == ' ' || *s == '\t') ++s;
  const char* e = s + strlen(s);
  while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) --e;
  for (const char* p = s; p < e && n < sizeof(buf) - 1; ++p) buf[n++] = (char)toupper((unsigned char)*p);
  buf[n] = 0;
  if (n == 1 && isalnum((unsigned char)buf[0])) return (unsigned char)buf[0];
  if (n > 2 && buf[0] == '0' && buf[1] == 'X') {
    char* end = nullptr;
    long v = strtol(buf + 2, &end, 16);
    if (end && *end == 0 && v > 0 && v < 255) return (int)v;
    return 0;
  }
  struct Named { const char* name; int vk; };
  static const Named kNames[] = {
      {"MOUSE1", 1}, {"LMB", 1}, {"LEFTMOUSE", 1}, {"MOUSE2", 2}, {"RMB", 2}, {"RIGHTMOUSE", 2},
      {"MOUSE3", 4}, {"MMB", 4}, {"MOUSE4", 5}, {"XBUTTON1", 5}, {"MOUSE5", 6}, {"XBUTTON2", 6},
      {"WHEELUP", 0x0E}, {"WHEELDOWN", 0x0F},
      {"BACKSPACE", 8}, {"BACK", 8}, {"TAB", 9}, {"ENTER", 13}, {"RETURN", 13},
      {"SHIFT", 16}, {"LSHIFT", 0xA0}, {"LEFT_SHIFT", 0xA0}, {"LEFTSHIFT", 0xA0},
      {"RSHIFT", 0xA1}, {"RIGHT_SHIFT", 0xA1}, {"RIGHTSHIFT", 0xA1},
      {"CTRL", 17}, {"CONTROL", 17}, {"LCTRL", 0xA2}, {"LCONTROL", 0xA2}, {"LEFT_CTRL", 0xA2}, {"LEFTCTRL", 0xA2},
      {"RCTRL", 0xA3}, {"RCONTROL", 0xA3}, {"RIGHT_CTRL", 0xA3}, {"RIGHTCTRL", 0xA3},
      {"ALT", 18}, {"MENU", 18}, {"LALT", 0xA4}, {"LMENU", 0xA4}, {"LEFT_ALT", 0xA4}, {"LEFTALT", 0xA4},
      {"RALT", 0xA5}, {"RMENU", 0xA5}, {"RIGHT_ALT", 0xA5}, {"RIGHTALT", 0xA5},
      {"CAPSLOCK", 0x14}, {"CAPS", 0x14}, {"ESC", 27}, {"ESCAPE", 27}, {"SPACE", 32}, {"SPACEBAR", 32},
      {"PAGEUP", 0x21}, {"PGUP", 0x21}, {"PAGEDOWN", 0x22}, {"PGDN", 0x22}, {"END", 0x23}, {"HOME", 0x24},
      {"LEFT", 37}, {"ARROW_LEFT", 37}, {"UP", 38}, {"ARROW_UP", 38}, {"RIGHT", 39}, {"ARROW_RIGHT", 39},
      {"DOWN", 40}, {"ARROW_DOWN", 40}, {"INSERT", 0x2D}, {"INS", 0x2D}, {"DELETE", 0x2E}, {"DEL", 0x2E},
      {"NUM0", 0x60}, {"NUMPAD0", 0x60}, {"NUM1", 0x61}, {"NUMPAD1", 0x61}, {"NUM2", 0x62}, {"NUMPAD2", 0x62},
      {"NUM3", 0x63}, {"NUMPAD3", 0x63}, {"NUM4", 0x64}, {"NUMPAD4", 0x64}, {"NUM5", 0x65}, {"NUMPAD5", 0x65},
      {"NUM6", 0x66}, {"NUMPAD6", 0x66}, {"NUM7", 0x67}, {"NUMPAD7", 0x67}, {"NUM8", 0x68}, {"NUMPAD8", 0x68},
      {"NUM9", 0x69}, {"NUMPAD9", 0x69},
      {"F1", 0x70}, {"F2", 0x71}, {"F3", 0x72}, {"F4", 0x73}, {"F5", 0x74}, {"F6", 0x75},
      {"F7", 0x76}, {"F8", 0x77}, {"F9", 0x78}, {"F10", 0x79}, {"F11", 0x7A}, {"F12", 0x7B},
      {"SEMICOLON", 0xBA}, {"EQUALS", 0xBB}, {"PLUS", 0xBB}, {"COMMA", 0xBC}, {"MINUS", 0xBD},
      {"PERIOD", 0xBE}, {"DOT", 0xBE}, {"SLASH", 0xBF}, {"GRAVE", 0xC0}, {"TILDE", 0xC0},
      {"LBRACKET", 0xDB}, {"BACKSLASH", 0xDC}, {"RBRACKET", 0xDD}, {"QUOTE", 0xDE}, {"APOSTROPHE", 0xDE},
  };
  for (const Named& k : kNames) if (strcmp(buf, k.name) == 0) return k.vk;
  return 0;
}

// ---- HID / protocolo RongYuan -------------------------------------------------

std::atomic<int> g_pressUsage[256];  // pressao 0..1000 por HID usage (pagina 7)
std::atomic<int> g_downUsage[256];   // 0/1: toque confirmado (depois do debounce)
std::atomic<DWORD> g_lastReportMs[256]; // ultimo relatorio da tecla (para o stale)
int g_streak[256];                   // so a thread do HID
BYTE g_assign[512];                  // atribuicoes atuais do teclado (128 slots x 4 bytes)
volatile LONG g_stop = 0;
HANDLE g_ctrl = INVALID_HANDLE_VALUE;
HANDLE g_input = INVALID_HANDLE_VALUE;
HANDLE g_thread = nullptr;
HANDLE g_cfgThread = nullptr;
void* volatile g_origGamepadState = nullptr;

void MakeRequest(BYTE cmd, BYTE a, BYTE b, BYTE page, BYTE r[65]) {
  ZeroMemory(r, 65);
  r[1] = cmd; r[2] = a; r[3] = b; r[4] = page;
  unsigned sum = 0;
  for (int i = 1; i <= 7; ++i) sum += r[i];
  r[8] = (BYTE)(255u - sum);
  if (cmd == 0xe5 || cmd == 0x8a) memset(r + 9, 255, 56);
}

// O driver espera 10 ms antes de cada SET_FEATURE e le a resposta em ate 100 ms.
template <class Valid>
bool Query(HANDLE ctrl, BYTE cmd, BYTE a, BYTE b, BYTE page, BYTE reply[65], Valid valid) {
  BYTE req[65];
  MakeRequest(cmd, a, b, page, req);
  Sleep(10);
  if (!HidD_SetFeature(ctrl, req, 65)) return false;
  DWORD deadline = GetTickCount() + 100;
  do {
    Sleep(10);
    ZeroMemory(reply, 65);
    if (HidD_GetFeature(ctrl, reply, 65) && valid(reply)) return true;
  } while (GetTickCount() < deadline);
  return false;
}

bool ValidAssignments(const BYTE* r) {
  if (r[0] != 0) return false;
  for (int i = 1; i < 65; i += 4)
    if (r[i] > 0x20 || r[i + 3] == 255 || (r[i] == 0 && r[i + 3] != 0)) return false;
  return true;
}

struct Collections {
  std::wstring ctrl, input;
  bool ok() const { return !ctrl.empty() && !input.empty(); }
};

Collections FindCollections() {
  Collections out;
  GUID guid;
  HidD_GetHidGuid(&guid);
  HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
  if (set == INVALID_HANDLE_VALUE) return out;
  for (DWORD i = 0;; ++i) {
    SP_DEVICE_INTERFACE_DATA iface;
    iface.cbSize = sizeof(iface);
    if (!SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &iface)) {
      if (GetLastError() == ERROR_NO_MORE_ITEMS) break;
      continue;
    }
    DWORD bytes = 0;
    SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &bytes, nullptr);
    if (bytes < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
    std::vector<BYTE> mem(bytes);
    auto* detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)mem.data();
    detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
    SP_DEVINFO_DATA dev;
    dev.cbSize = sizeof(dev);
    if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, bytes, nullptr, &dev)) continue;
    HANDLE meta = CreateFileW(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (meta == INVALID_HANDLE_VALUE) continue;
    HIDD_ATTRIBUTES attr;
    attr.Size = sizeof(attr);
    PHIDP_PREPARSED_DATA pp = nullptr;
    HIDP_CAPS caps;
    if (HidD_GetAttributes(meta, &attr) && attr.VendorID == kVID && attr.ProductID == kPID &&
        HidD_GetPreparsedData(meta, &pp) && HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) {
      // mi_02: vendor page, usage 2, feature 65 (controle). col05: usage 1, input 32 (stream).
      if (caps.UsagePage == 0xFFFF && caps.Usage == 2 && caps.FeatureReportByteLength == 65)
        out.ctrl = detail->DevicePath;
      if (caps.UsagePage == 0xFFFF && caps.Usage == 1 && caps.InputReportByteLength == 32)
        out.input = detail->DevicePath;
    }
    if (pp) HidD_FreePreparsedData(pp);
    CloseHandle(meta);
  }
  SetupDiDestroyDeviceInfoList(set);
  return out;
}

void DisableStream() {
  if (g_ctrl == INVALID_HANDLE_VALUE) return;
  BYTE req[65];
  MakeRequest(0x1b, 0, 0, 0, req);
  Sleep(10);
  HidD_SetFeature(g_ctrl, req, 65);
}

void CloseDevice() {
  DisableStream();
  for (int i = 0; i < 256; ++i) {
    g_pressUsage[i].store(0, std::memory_order_relaxed);
    g_downUsage[i].store(0, std::memory_order_relaxed);
    g_lastReportMs[i].store(0, std::memory_order_relaxed);
    g_streak[i] = 0;
  }
  if (g_input != INVALID_HANDLE_VALUE) { CloseHandle(g_input); g_input = INVALID_HANDLE_VALUE; }
  if (g_ctrl != INVALID_HANDLE_VALUE) { CloseHandle(g_ctrl); g_ctrl = INVALID_HANDLE_VALUE; }
}

bool OpenDevice() {
  Collections c = FindCollections();
  if (!c.ok()) return false;
  HANDLE ctrl = CreateFileW(c.ctrl.c_str(), GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (ctrl == INVALID_HANDLE_VALUE) return false;
  BYTE rep[65];
  bool identified = Query(ctrl, 0x8f, 0, 0, 0, rep,
                          [](const BYTE* x) { return x[0] == 0 && x[1] == 0x8f; });
  unsigned board = identified ? (rep[2] | (rep[3] << 8) | (rep[4] << 16) | (rep[5] << 24)) : 0;
  if (board != kBoardTac75) {
    // Outro teclado no mesmo VID/PID: nao envia comandos e tenta de novo depois.
    CloseHandle(ctrl);
    return false;
  }
  // Matriz de atribuicoes atual (128 slots x 4 bytes = 8 paginas de 64 bytes):
  // slot -> HID usage da tecla fisica naquele slot.
  BYTE profile = 1;
  if (Query(ctrl, 0x84, 255, 0, 0, rep,
            [](const BYTE* x) { return x[0] == 0 && x[1] == 0x84 && x[2] < 8; }))
    profile = rep[2];
  ZeroMemory(g_assign, sizeof(g_assign));
  for (BYTE page = 0; page < 8; ++page)
    if (Query(ctrl, 0x8a, profile, 255, page, rep, ValidAssignments))
      memcpy(g_assign + page * 64, rep + 1, 64);

  HANDLE input = CreateFileW(c.input.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (input == INVALID_HANDLE_VALUE) { CloseHandle(ctrl); return false; }
  HidD_SetNumInputBuffers(input, 128);
  HidD_FlushQueue(input);

  BYTE en[65];
  MakeRequest(0x1b, 1, 0, 0, en);
  Sleep(10);
  if (!HidD_SetFeature(ctrl, en, 65)) { CloseHandle(input); CloseHandle(ctrl); return false; }
  g_ctrl = ctrl;
  g_input = input;
  Log("hid ok: board=%u stream=on", board);
  return true;
}

// ---- Papeis analogicos do bindings.ini ----------------------------------------

enum RoleId {
  R_LT = 0, R_RT, R_MOVE_LEFT, R_MOVE_RIGHT, R_MOVE_DOWN, R_MOVE_UP,
  R_LOOK_LEFT, R_LOOK_RIGHT, R_LOOK_DOWN, R_LOOK_UP,
  R_PITCH_FWD, R_PITCH_BACK, R_COUNT
};

struct RoleKeys { int count; BYTE vk[8]; };
SRWLOCK g_lock = SRWLOCK_INIT;
RoleKeys g_roles[R_COUNT];
volatile LONG g_analogVk[256]; // 1 = tecla ligada a um controle analogico

struct RoleDef { const char* name; int role; };
static const RoleDef kRoleDefs[] = {
    {"LT", R_LT}, {"RT", R_RT},
    {"MoveLeft", R_MOVE_LEFT}, {"MoveRight", R_MOVE_RIGHT}, {"MoveDown", R_MOVE_DOWN}, {"MoveUp", R_MOVE_UP},
    {"LookLeft", R_LOOK_LEFT}, {"LookRight", R_LOOK_RIGHT}, {"LookDown", R_LOOK_DOWN}, {"LookUp", R_LOOK_UP},
    {"AircraftPitchForward", R_PITCH_FWD}, {"AircraftPitchBack", R_PITCH_BACK},
};

void AddRoleKey(RoleKeys roles[R_COUNT], int role, int vk) {
  // Mouse, roda e modificadores (Shift/Ctrl/Alt) continuam botao (digitais).
  if (!IsKeyboardVk(vk) || IsModifierVk(vk)) return;
  RoleKeys& r = roles[role];
  for (int i = 0; i < r.count; ++i) if (r.vk[i] == vk) return;
  if (r.count < 8) r.vk[r.count++] = (BYTE)vk;
}

void DefaultRoles(RoleKeys roles[R_COUNT]) {
  ZeroMemory(roles, sizeof(RoleKeys) * R_COUNT);
  AddRoleKey(roles, R_MOVE_UP, 'W');
  AddRoleKey(roles, R_MOVE_DOWN, 'S');
  AddRoleKey(roles, R_MOVE_LEFT, 'A');
  AddRoleKey(roles, R_MOVE_RIGHT, 'D');
  AddRoleKey(roles, R_LOOK_UP, 'I');
  AddRoleKey(roles, R_LOOK_DOWN, 'K');
  AddRoleKey(roles, R_LOOK_LEFT, 'J');
  AddRoleKey(roles, R_LOOK_RIGHT, 'L');
}

void ApplyRoles(const RoleKeys roles[R_COUNT]) {
  LONG av[256] = {0};
  for (int r = 0; r < R_COUNT; ++r)
    for (int i = 0; i < roles[r].count; ++i) {
      BYTE vk = roles[r].vk[i];
      av[vk] = 1;
      // Modificador generico: o VODKA le os lados (0xA0..0xA5) via GetAsyncKeyState.
      if (vk == 0x10) { av[0xA0] = 1; av[0xA1] = 1; }
      if (vk == 0x11) { av[0xA2] = 1; av[0xA3] = 1; }
      if (vk == 0x12) { av[0xA4] = 1; av[0xA5] = 1; }
    }
  AcquireSRWLockExclusive(&g_lock);
  memcpy(g_roles, roles, sizeof(RoleKeys) * R_COUNT);
  ReleaseSRWLockExclusive(&g_lock);
  for (int vk = 0; vk < 256; ++vk) InterlockedExchange(&g_analogVk[vk], av[vk]);
}

// Le o bindings.ini (mesmo formato do VODKA): linhas Nome = Tecla[, Tecla...].
void ParseBindings(const char* text, RoleKeys roles[R_COUNT]) {
  ZeroMemory(roles, sizeof(RoleKeys) * R_COUNT);
  const char* p = text;
  if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
  while (*p) {
    const char* eol = strchr(p, '\n');
    size_t len = eol ? (size_t)(eol - p) : strlen(p);
    char line[512];
    if (len >= sizeof(line)) len = sizeof(line) - 1;
    memcpy(line, p, len);
    line[len] = 0;
    p = eol ? eol + 1 : p + strlen(p);
    char* hash = strchr(line, '#');
    if (hash) *hash = 0;
    char* s = line;
    while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
    char* e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
    if (!*s || (*s == '[' && e[-1] == ']')) continue;
    char* eq = strchr(s, '=');
    if (!eq) continue;
    *eq = 0;
    char* name = s;
    char* ne = name + strlen(name);
    while (ne > name && (ne[-1] == ' ' || ne[-1] == '\t')) *--ne = 0;
    char* val = eq + 1;
    while (*val == ' ' || *val == '\t') ++val;
    int role = -1;
    for (const RoleDef& def : kRoleDefs)
      if (_stricmp(name, def.name) == 0) { role = def.role; break; }
    if (role < 0) continue;
    char lower[32];
    size_t vl = strlen(val);
    if (vl < sizeof(lower)) {
      for (size_t i = 0; i <= vl; ++i) lower[i] = (char)tolower((unsigned char)val[i]);
      if (vl == 0 || strcmp(lower, "none") == 0 || strcmp(lower, "unbound") == 0 || strcmp(lower, "off") == 0)
        continue;
    }
    char* tok = val;
    while (tok && *tok) {
      char* comma = strchr(tok, ',');
      if (comma) *comma = 0;
      int vk = ParseKeyName(tok);
      if (vk) AddRoleKey(roles, role, vk);
      tok = comma ? comma + 1 : nullptr;
    }
  }
}

void ResolveBindingsPath(wchar_t* out, size_t outCount) {
  DWORD n = GetEnvironmentVariableW(L"LARP_MNK_BINDINGS", out, (DWORD)outCount);
  if (n > 0 && n < outCount) return;
  wchar_t exe[MAX_PATH];
  DWORD en = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (!en || en >= MAX_PATH) { out[0] = 0; return; }
  wchar_t* slash = wcsrchr(exe, L'\\');
  if (slash) *slash = 0; // exe dir
  std::vector<std::wstring> cands;
  wchar_t* base = wcsrchr(exe, L'\\');
  if (base && _wcsicmp(base + 1, L"bin") == 0) {
    std::wstring parent(exe, base - exe);
    cands.push_back(parent + L"\\bindings.ini");
  }
  cands.push_back(std::wstring(exe) + L"\\bindings.ini");
  wchar_t lad[1024];
  DWORD ln = GetEnvironmentVariableW(L"LOCALAPPDATA", lad, 1024);
  if (ln > 0 && ln < 1024) cands.push_back(std::wstring(lad) + L"\\larp\\bindings.ini");
  std::wstring chosen = std::wstring(exe) + L"\\bindings.ini"; // onde o VODKA cria por padrao
  for (const std::wstring& c : cands) {
    DWORD a = GetFileAttributesW(c.c_str());
    if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) { chosen = c; break; }
  }
  wcsncpy(out, chosen.c_str(), outCount - 1);
  out[outCount - 1] = 0;
}

DWORD WINAPI ConfigWatch(LPVOID) {
  RoleKeys defaults[R_COUNT];
  DefaultRoles(defaults);
  ApplyRoles(defaults);
  wchar_t path[MAX_PATH];
  path[0] = 0;
  bool logged = false;
  while (!g_stop) {
    if (!path[0]) ResolveBindingsPath(path, MAX_PATH);
    if (path[0]) {
      FILE* f = _wfopen(path, L"rb");
      if (f) {
        std::string text;
        char buf[4096];
        size_t r;
        while ((r = fread(buf, 1, sizeof(buf), f)) > 0 && text.size() < 65536) text.append(buf, r);
        fclose(f);
        RoleKeys roles[R_COUNT];
        ParseBindings(text.c_str(), roles);
        ApplyRoles(roles);
        if (!logged) {
          logged = true;
          char narrow[MAX_PATH * 2 + 1];
          WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, sizeof(narrow), nullptr, nullptr);
          Log("bindings ok: %s", narrow);
          char summary[160];
          int at = 0;
          summary[0] = 0;
          for (int r = 0; r < R_COUNT && at < 100; ++r)
            if (roles[r].count)
              at += snprintf(summary + at, sizeof(summary) - at, "%s=%02X ", kRoleDefs[r].name, roles[r].vk[0]);
          if (summary[0]) Log("analog keys: %s", summary);
        }
      }
    }
    for (int i = 0; i < 5 && !g_stop; ++i) Sleep(100);
  }
  return 0;
}

// ---- Gancho no pad do VODKA ---------------------------------------------------

struct PadState { // layout da struct PadState do gameinput.rs (28 bytes)
  unsigned buttons;
  float left_trigger, right_trigger, left_x, left_y, right_x, right_y;
};

using GamepadStateFn = bool (*)(const void*, PadState*);
using GetAsyncKeyStateFn = SHORT (WINAPI*)(int);
GetAsyncKeyStateFn g_origGetAsyncKeyState = nullptr;

// O VODKA so enxerga uma tecla quando o teclado dispara a tecla digital (no
// ponto de atuacao). Para teclas ligadas a controles ANALOGICOS, qualquer toque
// (raw >= kTouchRaw) ja conta como pressionada; a intensidade vem do ApplyPressure.
// Teclas de BOTAO nao entram aqui: seguem o comportamento digital normal.
SHORT WINAPI HookGetAsyncKeyState(int vk) {
  if (vk > 0 && vk < 256 && g_analogVk[vk]) {
    BYTE u1 = g_vkU1[vk], u2 = g_vkU2[vk];
    if ((u1 && g_downUsage[u1].load(std::memory_order_relaxed)) ||
        (u2 && g_downUsage[u2].load(std::memory_order_relaxed)))
      return (SHORT)0x8000;
  }
  return g_origGetAsyncKeyState ? g_origGetAsyncKeyState(vk) : 0;
}

// Troca as entradas da IAT do vodka.exe que apontam para GetAsyncKeyState.
bool PatchGetAsyncKeyState() {
  HMODULE user = GetModuleHandleW(L"user32.dll");
  if (!user) return false;
  g_origGetAsyncKeyState = (GetAsyncKeyStateFn)GetProcAddress(user, "GetAsyncKeyState");
  if (!g_origGetAsyncKeyState) return false;
  BYTE* base = (BYTE*)GetModuleHandleW(nullptr);
  auto* dos = (IMAGE_DOS_HEADER*)base;
  auto* nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
  DWORD impRva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
  DWORD impSize = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].Size;
  if (!impRva || !impSize) return false;
  int count = 0;
  for (auto* desc = (IMAGE_IMPORT_DESCRIPTOR*)(base + impRva); desc->Name; ++desc) {
    if (!desc->FirstThunk) continue;
    auto* thunk = (IMAGE_THUNK_DATA*)(base + desc->FirstThunk);
    auto* orig = (IMAGE_THUNK_DATA*)(base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
    for (; orig->u1.AddressOfData; ++thunk, ++orig) {
      if (orig->u1.Ordinal & IMAGE_ORDINAL_FLAG64) continue;
      auto* name = (IMAGE_IMPORT_BY_NAME*)(base + orig->u1.AddressOfData);
      if (strcmp((const char*)name->Name, "GetAsyncKeyState") != 0) continue;
      DWORD old = 0;
      if (!VirtualProtect(&thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) continue;
      thunk->u1.Function = (ULONG_PTR)&HookGetAsyncKeyState;
      DWORD tmp = 0;
      VirtualProtect(&thunk->u1.Function, sizeof(void*), old, &tmp);
      ++count;
    }
  }
  if (count) Log("GetAsyncKeyState hook ok (%d)", count);
  return count > 0;
}

// Pressao (0..1) e se a tecla esta ativa agora ou soltou ha menos de kStaleMs.
// Quando "active" mas "press" e 0, o VODKA ainda tem o estado digital antigo e
// a multiplicacao por 0 zera esse resto em vez de deixar sair forca total.
struct RoleState { float press; bool active; };

RoleState RoleCurrent(const RoleKeys& role, DWORD now) {
  int best = 0;
  bool down = false;
  DWORD last = 0;
  for (int i = 0; i < role.count; ++i) {
    BYTE vk = role.vk[i];
    BYTE u1 = g_vkU1[vk], u2 = g_vkU2[vk];
    for (int side = 0; side < 2; ++side) {
      BYTE u = side ? u2 : u1;
      if (!u) continue;
      if (g_downUsage[u].load(std::memory_order_relaxed)) {
        down = true;
        int p = g_pressUsage[u].load(std::memory_order_relaxed);
        if (p > best) best = p;
      }
      DWORD t = g_lastReportMs[u].load(std::memory_order_relaxed);
      if (t > last) last = t;
    }
  }
  RoleState out;
  out.press = down && best > 0 ? best * 0.001f : 0.0f;
  if (out.press > 1.0f) out.press = 1.0f;
  out.active = down || (last != 0 && (DWORD)(now - last) <= kStaleMs);
  return out;
}

void ApplyPressure(PadState* pad) {
  RoleKeys roles[R_COUNT];
  AcquireSRWLockShared(&g_lock);
  memcpy(roles, g_roles, sizeof(roles));
  ReleaseSRWLockShared(&g_lock);
  DWORD now = GetTickCount();
  RoleState rs[R_COUNT];
  bool any = false;
  for (int i = 0; i < R_COUNT; ++i) {
    rs[i] = RoleCurrent(roles[i], now);
    if (rs[i].active) any = true;
  }
  if (!any) return;
  const float pLT = rs[R_LT].press, pRT = rs[R_RT].press;
  const float pML = rs[R_MOVE_LEFT].press, pMR = rs[R_MOVE_RIGHT].press;
  const float pMD = rs[R_MOVE_DOWN].press, pMU = rs[R_MOVE_UP].press;
  const float pLL = rs[R_LOOK_LEFT].press, pLR = rs[R_LOOK_RIGHT].press;
  const float pLD = rs[R_LOOK_DOWN].press, pLU = rs[R_LOOK_UP].press;
  const float pPF = rs[R_PITCH_FWD].press, pPB = rs[R_PITCH_BACK].press;
  const bool hLT = rs[R_LT].active, hRT = rs[R_RT].active;
  const bool hML = rs[R_MOVE_LEFT].active, hMR = rs[R_MOVE_RIGHT].active;
  const bool hMD = rs[R_MOVE_DOWN].active, hMU = rs[R_MOVE_UP].active;
  const bool hLL = rs[R_LOOK_LEFT].active, hLR = rs[R_LOOK_RIGHT].active;
  const bool hLD = rs[R_LOOK_DOWN].active, hLU = rs[R_LOOK_UP].active;
  const bool hPF = rs[R_PITCH_FWD].active, hPB = rs[R_PITCH_BACK].active;
  bool lmb = g_origGetAsyncKeyState && (g_origGetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
  bool rmb = g_origGetAsyncKeyState && (g_origGetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;

  // Gatilhos: RT pode vir de tecla ligada ao RT (RT = E), de um botao do mouse
  // (RT = Mouse1) ou, dirigindo/pilotando, do MoveUp (gas). LT idem com MoveDown.
  bool rtFromKey = hRT && !lmb && pad->right_trigger > 0.0f;
  bool rtFromMoveUp = hMU && !hRT && !lmb && pad->right_trigger > 0.0f;
  if (rtFromKey) pad->right_trigger *= pRT;
  else if (rtFromMoveUp) pad->right_trigger *= pMU;
  bool ltFromKey = hLT && !rmb && pad->left_trigger > 0.0f;
  bool ltFromMoveDown = hMD && !hLT && !rmb && pad->left_trigger > 0.0f;
  if (ltFromKey) pad->left_trigger *= pLT;
  else if (ltFromMoveDown) pad->left_trigger *= pMD;

  // Stick esquerdo: Y = MoveUp/MoveDown a pe (ou pitch na aeronave); X = MoveLeft/Right.
  // Quando MoveUp/Down virou gatilho (carro/aviao), o Y pode ser o lean/pitch e nao
  // deve ser escalado pela tecla do gatilho.
  if (pad->left_y > 0.0f) {
    if (rtFromMoveUp) {
      // Aeronave: MoveUp foi para o RT, entao o Y e o pitch (se a tecla for analogica).
      // pPF = 0 com hPF ativo (logo apos soltar) zera o resto digital do pitch.
      if (hPF) pad->left_y *= pPF;
    } else if (hMU) {
      // pMU = 0 com hMU ativo (logo apos soltar) zera o resto digital do VODKA.
      pad->left_y *= pMU;
    }
  } else if (pad->left_y < 0.0f) {
    if (ltFromMoveDown) {
      if (hPB) pad->left_y *= pPB;
    } else if (hMD) {
      pad->left_y *= pMD;
    }
  }
  if (hMR && pad->left_x > 0.0f) pad->left_x *= pMR;
  if (hML && pad->left_x < 0.0f) pad->left_x *= pML;

  // Stick direito (Look*): so escala o eixo cuja tecla esta pressionada (ou zera
  // o resto digital logo apos soltar).
  if (hLR && pad->right_x > 0.0f) pad->right_x *= pLR;
  if (hLL && pad->right_x < 0.0f) pad->right_x *= pLL;
  if (hLU && pad->right_y > 0.0f) pad->right_y *= pLU;
  if (hLD && pad->right_y < 0.0f) pad->right_y *= pLD;
}

bool HookGamepadState(const void* self, PadState* out) {
  auto orig = (GamepadStateFn)g_origGamepadState;
  if (!orig) return false;
  bool ok = orig(self, out);
  if (ok && out) ApplyPressure(out);
  return ok;
}

// Le a vtable estatica READING (25 ponteiros) do modulo principal e troca a entrada
// 0xb0 (gamepad_state) pelo gancho. O padrao e unico no vodka.exe 0.7.3.
bool PatchVtable() {
  static void** entry = nullptr;
  if (entry) return true;
  BYTE* base = (BYTE*)GetModuleHandleW(nullptr);
  auto* dos = (IMAGE_DOS_HEADER*)base;
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
  auto* nt = (IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
  uintptr_t lo = (uintptr_t)base, hi = lo + nt->OptionalHeader.SizeOfImage;
  IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
  for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s) {
    if (!(sec[s].Characteristics & IMAGE_SCN_MEM_READ) || (sec[s].Characteristics & IMAGE_SCN_MEM_EXECUTE))
      continue;
    BYTE* start = base + sec[s].VirtualAddress;
    SIZE_T len = sec[s].Misc.VirtualSize;
    for (SIZE_T off = 0; off + 25 * sizeof(void*) <= len; off += 8) {
      uintptr_t* p = (uintptr_t*)(start + off);
      uintptr_t nothing = p[7];
      if (nothing < lo || nothing >= hi) continue;
      bool ok = true;
      for (int i = 0; i < 25 && ok; ++i)
        if (p[i] < lo || p[i] >= hi) ok = false;
      for (int i = 8; i <= 13 && ok; ++i) if (p[i] != nothing) ok = false;
      for (int i = 16; i <= 21 && ok; ++i) if (p[i] != nothing) ok = false;
      if (p[23] != nothing || p[24] != nothing) ok = false;
      if (p[1] == nothing || p[4] == nothing || p[14] == nothing || p[15] == nothing || p[22] == nothing)
        ok = false;
      if (!ok) continue;
      DWORD old = 0;
      if (!VirtualProtect(&p[22], sizeof(void*), PAGE_READWRITE, &old)) continue;
      g_origGamepadState = (void*)p[22];
      p[22] = (uintptr_t)&HookGamepadState;
      DWORD tmp = 0;
      VirtualProtect(&p[22], sizeof(void*), old, &tmp);
      entry = (void**)&p[22];
      return true;
    }
  }
  return false;
}

DWORD WINAPI Worker(LPVOID) {
  FillVkTables();
  PatchGetAsyncKeyState();
  bool patched = false;
  int patchTries = 0;
  while (!g_stop) {
    if (!patched && patchTries < 50) {
      ++patchTries;
      patched = PatchVtable();
      if (patched) Log("vtable ok (gamepad_state em 0x%llX)", (unsigned long long)g_origGamepadState);
      else if (patchTries == 50) Log("vtable READING nao encontrada neste processo");
    }
    if (g_input == INVALID_HANDLE_VALUE) {
      if (!OpenDevice()) { Sleep(500); continue; }
    }
    BYTE buf[64];
    DWORD n = 0;
    if (!ReadFile(g_input, buf, sizeof(buf), &n, nullptr)) {
      if (g_stop) break;
      Log("read falhou err=%lu; reabrindo", GetLastError());
      CloseDevice();
      Sleep(250);
      continue;
    }
    if (n >= 5 && buf[0] == 5 && buf[1] == 0x1b && buf[4] < 128) {
      unsigned slot = buf[4];
      const BYTE* a = g_assign + slot * 4;
      if (a[0] == 0 && a[1] == 0 && a[3] == 0 && a[2] != 0) {
        BYTE u = a[2];
        unsigned raw = buf[2] | ((unsigned)buf[3] << 8);
        if (raw >= (unsigned)kTouchRaw) {
          g_lastReportMs[u].store(GetTickCount(), std::memory_order_relaxed);
          if (g_streak[u] < 1000000) ++g_streak[u];
          unsigned long long v = (unsigned long long)raw * 1000ull / kFullRaw;
          g_pressUsage[u].store(v > 1000 ? 1000 : (int)v, std::memory_order_relaxed);
          // So confirma o toque depois de kDownSamples amostras seguidas acima do
          // limiar: uma amostra isolada de contato (bounce) nao vira tecla pressionada.
          if (g_streak[u] >= kDownSamples) g_downUsage[u].store(1, std::memory_order_relaxed);
        } else {
          bool wasActive = g_streak[u] > 0 || g_downUsage[u].load(std::memory_order_relaxed) != 0;
          if (wasActive) g_lastReportMs[u].store(GetTickCount(), std::memory_order_relaxed);
          g_streak[u] = 0;
          g_pressUsage[u].store(0, std::memory_order_relaxed);
          g_downUsage[u].store(0, std::memory_order_relaxed);
        }
      }
    }
  }
  return 0;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(inst);
    g_hinst = inst;
    Log("carregado");
    InterlockedExchange(&g_stop, 0);
    g_thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    g_cfgThread = CreateThread(nullptr, 0, ConfigWatch, nullptr, 0, nullptr);
  } else if (reason == DLL_PROCESS_DETACH) {
    InterlockedExchange(&g_stop, 1);
    if (g_input != INVALID_HANDLE_VALUE) CancelIoEx(g_input, nullptr);
    if (g_ctrl != INVALID_HANDLE_VALUE) DisableStream();
    if (g_thread) WaitForSingleObject(g_thread, 200);
    if (g_cfgThread) WaitForSingleObject(g_cfgThread, 100);
    if (g_input != INVALID_HANDLE_VALUE) CloseHandle(g_input);
    if (g_ctrl != INVALID_HANDLE_VALUE) CloseHandle(g_ctrl);
  }
  return TRUE;
}
