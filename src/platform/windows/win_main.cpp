// GROUVI - interface nativa Win32. Janela quadrada e tradicional, sem frameworks.
// Telas: inicial, sala, configurações (também usada como configuração inicial na primeira abertura).
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <iphlpapi.h>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>
#include "audio_engine.h"
#include "session.h"
#include "config.h"
#include "updater.h"
#include "updater_platform.h"
#include "version.h"

using namespace grv;

enum {
    ID_NAME = 100, ID_CPORT, ID_CMAX, ID_CPASS, ID_CREATE, ID_JADDR, ID_JROOM, ID_JPASS, ID_JOIN, ID_STATUS, ID_OPEN_SET,
    ID_ROOMTITLE, ID_ROOMINFO, ID_LIST, ID_LEVEL, ID_LEVELLBL, ID_MUTE, ID_DEAF, ID_KICK, ID_LEAVE, ID_ROOM_SET,
    ID_SET_TITLE = 200, ID_SET_SUB, ID_TAB0, ID_TAB1, ID_TAB2, ID_TAB3,
    ID_P_UL = 210, ID_P_LITE, ID_P_NORMAL, ID_P_SUMMARY,
    ID_M_ANIM = 220, ID_M_FX, ID_M_AUTO, ID_M_TRAY, ID_M_NOTIFY, ID_M_NOISE, ID_M_UPD, ID_M_UPDMSG,
    ID_HK_RESET = 240, ID_SET_MSG, ID_SET_DONE,
    ID_T_BW = 250, ID_T_GBR, ID_T_MIX,
    ID_HK_BASE = 300, ID_HKCLR_BASE = 310,
    ID_TRAY_OPEN = 400, ID_TRAY_MUTE, ID_TRAY_EXIT
};
constexpr int ID_NETMSG = 270;
constexpr UINT WM_GRV_EVENT = WM_APP + 1, WM_TRAY = WM_APP + 2, WM_GRV_UPDATE = WM_APP + 3;
constexpr UINT_PTR TIMER_UI = 1, TIMER_TRIM = 2, TIMER_TRAYRM = 3;

// ---------------------------------------------------------------- estado global
static HWND g_hwnd;
static HFONT g_font, g_fontBig, g_fontBold, g_fontMed;
static HBRUSH g_brBg, g_brPanel;
static HICON g_icon16;
static AudioEngine *g_audio;
static Session *g_session;
static Config g_cfg;
static std::wstring g_cfgPath;
static std::vector<HWND> g_home, g_room, g_setCommon, g_setPage[4], g_netBanner;
static std::vector<std::wstring> g_listText;
static std::vector<int> g_listIds;
static int g_page = 0, g_prevPage = 0, g_curTab = 0, g_volTarget = -1;
// controle de volume (slider 0..1000) e estado da conexão
static vol::Warning g_volWarn;
static HWND g_volWnd = nullptr;
static int g_volPct = vol::kDefault, g_volPrev = vol::kDefault, g_netSecs = -1;   // g_netSecs >= 0: conexão perdida, segundos restantes
static bool g_volDrag = false, g_volModal = false;
static std::wstring g_volName;
constexpr int VP_W = 292, VP_H = 128;
static bool g_inRoom = false, g_muted = false, g_deaf = false, g_syncing = false, g_trayAdded = false;
static bool g_hkOk[A_Count];
static float g_meter = 0.f;
static int g_meterBand = -1;
static std::map<int, std::string> g_prevPeople;
static bool g_haveBaseline = false;
static UINT g_wmTaskbar;

// ---------------------------------------------------------------- utilidades
static std::wstring W(const std::string &s)
{
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
    std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), &w[0], n); return w;
}
static std::string U(const std::wstring &w)
{
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0); WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), &s[0], n, nullptr, nullptr); return s;
}
static std::wstring getText(int id)
{
    HWND h = GetDlgItem(g_hwnd, id);
    int n = GetWindowTextLengthW(h);
    std::wstring s(n + 1, 0); GetWindowTextW(h, &s[0], n + 1); s.resize(n); return s;
}
static void setText(int id, const std::wstring &s) { SetWindowTextW(GetDlgItem(g_hwnd, id), s.c_str()); }
static void setStatus(const std::wstring &s) { setText(ID_STATUS, s); }
static bool isChecked(int id) { return SendMessageW(GetDlgItem(g_hwnd, id), BM_GETCHECK, 0, 0) == BST_CHECKED; }
static void setChecked(int id, bool on) { SendMessageW(GetDlgItem(g_hwnd, id), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }

// ---------------------------------------------------------------- temas de cor
struct Palette { COLORREF bg, panel, text, dim, btn, border, sel, selText, accent, danger, speak; };
static Palette pal()
{
    switch (g_cfg.theme) {
    case 0:   // preto e branco
        return {RGB(0, 0, 0), RGB(18, 18, 18), RGB(255, 255, 255), RGB(160, 160, 160), RGB(0, 0, 0), RGB(255, 255, 255),
                RGB(255, 255, 255), RGB(0, 0, 0), RGB(255, 255, 255), RGB(255, 255, 255), RGB(255, 255, 255)};
    case 2:   // mesclado: base preta/branca, botões cinza, destaque azul e alertas vermelhos
        return {RGB(0, 0, 0), RGB(20, 22, 26), RGB(255, 255, 255), RGB(154, 163, 173), RGB(38, 43, 51), RGB(70, 80, 95),
                RGB(45, 108, 223), RGB(255, 255, 255), RGB(45, 108, 223), RGB(214, 69, 69), RGB(214, 69, 69)};
    default:  // cinza, azul e vermelho
        return {RGB(43, 47, 54), RGB(31, 35, 41), RGB(230, 232, 234), RGB(154, 163, 173), RGB(58, 67, 80), RGB(86, 96, 112),
                RGB(45, 108, 223), RGB(255, 255, 255), RGB(45, 108, 223), RGB(214, 69, 69), RGB(45, 108, 223)};
    }
}
static COLORREF lighten(COLORREF c, int d)
{
    auto f = [d](int v) { return v + d > 255 ? 255 : v + d; };
    return RGB(f(GetRValue(c)), f(GetGValue(c)), f(GetBValue(c)));
}

static HWND mk(const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id, std::vector<HWND> &page, DWORD ex = 0)
{
    HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, g_hwnd, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    if (!lstrcmpW(cls, L"BUTTON")) {                       // caixas, rádios e grupos: estilo clássico, para aceitarem as cores do tema
        const DWORD t = style & BS_TYPEMASK;
        if (t == BS_AUTOCHECKBOX || t == BS_AUTORADIOBUTTON || t == BS_GROUPBOX) SetWindowTheme(c, L"", L"");
    }
    page.push_back(c);
    return c;
}

// ---------------------------------------------------------------- configuração (salva localmente)
static std::wstring configPath()
{
    wchar_t buf[MAX_PATH]; std::wstring dir;
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) dir = std::wstring(buf) + L"\\Grouvi";
    else { GetModuleFileNameW(nullptr, buf, MAX_PATH); dir = buf; dir = dir.substr(0, dir.find_last_of(L'\\')); }
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\config.ini";
}
static void loadConfig()
{
    g_cfgPath = configPath();
    std::string text;
    if (FILE *f = _wfopen(g_cfgPath.c_str(), L"rb")) {
        char b[1024]; size_t n;
        while ((n = fread(b, 1, sizeof b, f)) > 0 && text.size() < 65536) text.append(b, n);
        fclose(f);
    }
    g_cfg = Config::parse(text);                 // arquivo ausente ou corrompido -> padrões seguros
}
static void saveConfig()
{
    if (FILE *f = _wfopen(g_cfgPath.c_str(), L"wb")) { const std::string s = g_cfg.serialize(); fwrite(s.data(), 1, s.size(), f); fclose(f); }
}

// ---------------------------------------------------------------- bandeja, notificações, janela
static void addTray()
{
    if (g_trayAdded) return;
    NOTIFYICONDATAW n{}; n.cbSize = sizeof n; n.hWnd = g_hwnd; n.uID = 1;
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; n.uCallbackMessage = WM_TRAY; n.hIcon = g_icon16;
    lstrcpynW(n.szTip, L"GROUVI", 64);
    g_trayAdded = Shell_NotifyIconW(NIM_ADD, &n) != FALSE;
}
static void removeTray()
{
    if (!g_trayAdded) return;
    NOTIFYICONDATAW n{}; n.cbSize = sizeof n; n.hWnd = g_hwnd; n.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &n); g_trayAdded = false;
}
static bool windowActive() { return IsWindowVisible(g_hwnd) && !IsIconic(g_hwnd) && GetForegroundWindow() == g_hwnd; }

// Só avisa quando o Grouvi está em segundo plano (com a janela na frente, a tela já mostra tudo).
static void notify(const std::wstring &text)
{
    if (!g_cfg.notifications || windowActive()) return;
    addTray();
    NOTIFYICONDATAW n{}; n.cbSize = sizeof n; n.hWnd = g_hwnd; n.uID = 1; n.uFlags = NIF_INFO;
    lstrcpynW(n.szInfoTitle, L"GROUVI", 64); lstrcpynW(n.szInfo, text.c_str(), 256);
    n.dwInfoFlags = NIIF_NONE | NIIF_NOSOUND;
    Shell_NotifyIconW(NIM_MODIFY, &n);
    if (!g_cfg.tray) SetTimer(g_hwnd, TIMER_TRAYRM, 9000, nullptr);       // ícone temporário, some sozinho
}
static Updater g_upd;
static void trimMemory() { SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); }

static bool windowShown() { return IsWindowVisible(g_hwnd) && !IsIconic(g_hwnd); }
static void hideWindow()
{
    if (g_cfg.tray) {
        addTray();
        if (IsWindowVisible(g_hwnd) && !(g_cfg.animationsOn() && AnimateWindow(g_hwnd, 120, AW_BLEND | AW_HIDE))) ShowWindow(g_hwnd, SW_HIDE);
        trimMemory();
    } else {
        ShowWindow(g_hwnd, SW_MINIMIZE);
    }
}
static void showWindow()
{
    if (!IsWindowVisible(g_hwnd) && !(g_cfg.animationsOn() && AnimateWindow(g_hwnd, 120, AW_BLEND | AW_ACTIVATE))) ShowWindow(g_hwnd, SW_SHOW);
    if (IsIconic(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
    RedrawWindow(g_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    SetForegroundWindow(g_hwnd);
}

static void syncAutostart()
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    if (g_cfg.autostart) {
        wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH);
        const std::wstring v = L"\"" + std::wstring(p) + L"\" --minimizado";
        RegSetValueExW(k, L"Grouvi", 0, REG_SZ, (const BYTE *)v.c_str(), DWORD((v.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, L"Grouvi");
    }
    RegCloseKey(k);
}

// ---------------------------------------------------------------- atalhos globais
static void registerHotkeys()
{
    for (int a = 0; a < A_Count; ++a) {
        UnregisterHotKey(g_hwnd, 1 + a);
        g_hkOk[a] = true;
        const Key &k = g_cfg.keys[a];
        if (!k.empty()) g_hkOk[a] = RegisterHotKey(g_hwnd, 1 + a, UINT(k.mods) | MOD_NOREPEAT, k.vk) != FALSE;
    }
}

// ---------------------------------------------------------------- áudio: mudo / surdo
static void setMute(bool on)
{
    g_muted = on; g_audio->setMuted(on);
    setText(ID_MUTE, on ? L"Microfone mutado" : L"Mutar microfone");
    InvalidateRect(GetDlgItem(g_hwnd, ID_MUTE), nullptr, TRUE);
}
static void setDeaf(bool on)
{
    g_deaf = on; g_audio->setDeafened(on);
    setText(ID_DEAF, on ? L"Áudio desativado" : L"Desativar áudio");
    InvalidateRect(GetDlgItem(g_hwnd, ID_DEAF), nullptr, TRUE);
}

// ---------------------------------------------------------------- aplicar configuração (vale na hora)
static void applyMeterStyle()
{
    HWND pb = GetDlgItem(g_hwnd, ID_LEVEL);
    const Palette p = pal();
    SetWindowTheme(pb, L"", L"");
    SendMessageW(pb, PBM_SETBKCOLOR, 0, p.panel);
    SendMessageW(pb, PBM_SETBARCOLOR, 0, p.accent);
    g_meterBand = -1;
}
static void updateMeterVisibility()
{
    const int s = (g_page == 1 && g_cfg.showMeter()) ? SW_SHOW : SW_HIDE;
    ShowWindow(GetDlgItem(g_hwnd, ID_LEVEL), s); ShowWindow(GetDlgItem(g_hwnd, ID_LEVELLBL), s);
}
static void applyTheme()
{
    const Palette p = pal();
    if (g_brBg) DeleteObject(g_brBg);
    if (g_brPanel) DeleteObject(g_brPanel);
    g_brBg = CreateSolidBrush(p.bg); g_brPanel = CreateSolidBrush(p.panel);
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {                         // barra de título escura (Windows 10/11 recentes)
        typedef HRESULT(WINAPI * Fn)(HWND, DWORD, LPCVOID, DWORD);
        if (Fn f = (Fn)GetProcAddress(dwm, "DwmSetWindowAttribute")) { BOOL on = TRUE; f(g_hwnd, 20, &on, sizeof on); f(g_hwnd, 19, &on, sizeof on); }
        FreeLibrary(dwm);
    }
    applyMeterStyle();
    RedrawWindow(g_hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
}

static void applyAll()
{
    g_audio->setNoiseSuppression(g_cfg.noise);
    g_audio->setQuality(g_cfg.opusComplexity(), g_cfg.opusBitrate());
    g_session->setIdleMs(g_cfg.netIdleMs());
    if (g_inRoom) SetTimer(g_hwnd, TIMER_UI, UINT(g_cfg.uiIntervalMs()), nullptr);
    if (g_cfg.trimMemory()) SetTimer(g_hwnd, TIMER_TRIM, 30000, nullptr); else KillTimer(g_hwnd, TIMER_TRIM);
    updateMeterVisibility();
    applyMeterStyle();
    if (g_cfg.tray) addTray(); else if (!IsWindowVisible(g_hwnd) || IsIconic(g_hwnd)) { /* mantém o ícone até a janela voltar */ } else removeTray();
    syncAutostart();
}

// ---------------------------------------------------------------- páginas
static void syncSettingsUi();
static void updateNetBanner()
{
    const bool show = g_page == 1 && g_netSecs >= 0;
    if (show) {
        const std::wstring t = L"Conexão perdida. Aguardando sua internet retornar... " + std::to_wstring(g_netSecs) + L"s\nVocê continua na sala. Sem reconexão no prazo, será desconectado.";
        for (HWND h : g_netBanner) { SetWindowTextW(h, t.c_str()); SetWindowPos(h, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }
    }
    for (HWND h : g_netBanner) ShowWindow(h, show ? SW_SHOW : SW_HIDE);
}
static void showPage(int p)
{
    g_page = p;
    auto setv = [](std::vector<HWND> &v, bool on) { for (HWND h : v) ShowWindow(h, on ? SW_SHOW : SW_HIDE); };
    setv(g_home, p == 0); setv(g_room, p == 1); setv(g_setCommon, p == 2);
    for (int i = 0; i < 4; ++i) setv(g_setPage[i], p == 2 && i == g_curTab);
    if (p == 1) updateMeterVisibility();
    if (p == 2) syncSettingsUi();
    updateNetBanner();
}
static void openSettings()
{
    if (g_page != 2) g_prevPage = g_page;
    showPage(2);
}

static std::wstring localAddresses()
{
    std::wstring out; ULONG len = 0;
    const ULONG fl = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    GetAdaptersAddresses(AF_INET, fl, nullptr, nullptr, &len);
    std::vector<unsigned char> buf(len);
    auto *aa = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data());
    if (GetAdaptersAddresses(AF_INET, fl, nullptr, aa, &len) == NO_ERROR) {
        for (auto *a = aa; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto *u = a->FirstUnicastAddress; u; u = u->Next) {
                char ip[64] = {};
                inet_ntop(AF_INET, &((sockaddr_in *)u->Address.lpSockaddr)->sin_addr, ip, sizeof ip);
                out += W(ip) + L"   (" + a->FriendlyName + L")\r\n";
            }
        }
    }
    if (out.empty()) out = L"(nenhum adaptador de rede ativo encontrado)\r\n";
    return out;
}

static void refreshList(bool force = false)
{
    auto parts = g_session->participants();
    std::vector<std::wstring> texts; std::vector<int> ids;
    const uint8_t me = g_session->myId();
    for (auto &p : parts) {
        const bool speaking = (p.first == me) ? g_audio->localSpeaking() : g_audio->isSpeaking(p.first);
        std::wstring t = (speaking ? L"\u25CF  " : L"      ") + W(p.second);
        if (p.first == me) t += L"   (você)";
        if (p.first == 0) t += L"   [host]";
        texts.push_back(t); ids.push_back(p.first);
    }
    if (!force && texts == g_listText) return;
    HWND lb = GetDlgItem(g_hwnd, ID_LIST);
    int selId = -1; int sel = int(SendMessageW(lb, LB_GETCURSEL, 0, 0));
    if (sel >= 0 && sel < int(g_listIds.size())) selId = g_listIds[sel];
    SendMessageW(lb, WM_SETREDRAW, FALSE, 0);
    SendMessageW(lb, LB_RESETCONTENT, 0, 0);
    for (auto &t : texts) SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)t.c_str());
    for (size_t i = 0; i < ids.size(); ++i) if (ids[i] == selId) SendMessageW(lb, LB_SETCURSEL, i, 0);
    SendMessageW(lb, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(lb, nullptr, TRUE);
    g_listText = texts; g_listIds = ids;
}

// Avisa quando alguém entra ou sai (só se as notificações estiverem ligadas e o app em segundo plano).
static void checkPeopleChanges()
{
    std::map<int, std::string> now;
    for (auto &p : g_session->participants()) now[p.first] = p.second;
    if (g_haveBaseline) {
        const int me = g_session->myId();
        for (auto &kv : now) if (kv.first != me && !g_prevPeople.count(kv.first)) notify(W(kv.second) + L" entrou na sala");
        for (auto &kv : g_prevPeople) if (kv.first != me && !now.count(kv.first)) notify(W(kv.second) + L" saiu da sala");
    }
    g_prevPeople = now; g_haveBaseline = true;
}

static void showVolumeMenu(int x, int y)
{
    HWND lb = GetDlgItem(g_hwnd, ID_LIST);
    POINT pt{x, y};
    int idx;
    if (x == -1 && y == -1) {
        idx = int(SendMessageW(lb, LB_GETCURSEL, 0, 0));
        RECT r; GetWindowRect(lb, &r); pt.x = r.left + 20; pt.y = r.top + 20;
    } else {
        POINT cp = pt; ScreenToClient(lb, &cp);
        const LRESULT hit = SendMessageW(lb, LB_ITEMFROMPOINT, 0, MAKELPARAM(cp.x, cp.y));
        idx = HIWORD(hit) == 0 ? int(LOWORD(hit)) : -1;
    }
    if (idx < 0 || idx >= int(g_listIds.size())) return;
    const int id = g_listIds[idx];
    if (id == g_session->myId()) return;
    SendMessageW(lb, LB_SETCURSEL, idx, 0);
    g_volTarget = id;

    std::wstring name = g_listText[idx];
    size_t p = name.find_first_not_of(L"\u25CF ");
    if (p != std::wstring::npos) name = name.substr(p);
    g_volName = name;
    g_volPct = g_volPrev = vol::pctOfGain(g_audio->sourceGain(uint8_t(id)));
    g_volDrag = false; g_volModal = false;
    if (g_volWnd) DestroyWindow(g_volWnd);
    int px = pt.x, py = pt.y;
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    if (px + VP_W > sw) px = sw - VP_W;
    if (py + VP_H > sh) py = sh - VP_H;
    g_volWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"GrouviVol", L"", WS_POPUP | WS_BORDER, px, py, VP_W, VP_H,
                               g_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (g_volWnd) { ShowWindow(g_volWnd, SW_SHOW); SetForegroundWindow(g_volWnd); SetFocus(g_volWnd); }
}

// ---------------------------------------------------------------- slider de volume (janelinha própria, pintada à mão)
static bool volTargetPresent() { for (int id : g_listIds) if (id == g_volTarget) return true; return false; }
static void volApply(int pct)        // o que se ouve: até 499 sempre; acima disso só depois de aceitar o aviso
{
    if (g_volTarget >= 0 && volTargetPresent()) g_audio->setSourceGain(uint8_t(g_volTarget), vol::gainOf(g_volWarn.applied(pct)));
}
static void volSet(HWND h, int pct) { g_volPct = vol::clampPct(pct); volApply(g_volPct); InvalidateRect(h, nullptr, FALSE); }
static void volCommit(HWND h)        // depois de soltar a barra / mexer no teclado: só pergunta se precisar
{
    if (g_volWarn.needsConfirm(g_volPct)) {
        g_volModal = true;
        const std::wstring txt = W(vol::warningText()) + L"\n\nDeseja continuar com este volume?";
        const int r = MessageBoxW(h, txt.c_str(), L"GROUVI \u2014 Volume extremamente elevado", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        g_volModal = false;
        if (r == IDYES) { g_volWarn.accepted = true; g_volPrev = g_volPct; volApply(g_volPct); }
        else { g_volPct = g_volPrev; volApply(g_volPct); }
    } else { g_volPrev = g_volPct; volApply(g_volPct); }
    InvalidateRect(h, nullptr, FALSE);
}
static int volTrackX() { return 20; }
static int volTrackW() { return VP_W - 42; }
static int volTrackY() { return 70; }
static int volThumbX(int pct) { return volTrackX() + int(vol::posFromPct(pct) * float(volTrackW()) + 0.5f); }
static int volFromX(int x)
{
    float t = float(x - volTrackX()) / float(volTrackW()); t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
    return vol::snapToDefault(vol::pctFromPos(t));
}
static COLORREF volColor(const Palette &p, int pct)
{
    const vol::Zone z = vol::zoneOf(pct);
    return z == vol::Extreme ? p.danger : (z == vol::Elevated ? RGB(230, 168, 50) : p.accent);
}
static void volPaint(HWND h)
{
    PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
    RECT rc; GetClientRect(h, &rc);
    HDC m = CreateCompatibleDC(dc); HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom); HGDIOBJ ob = SelectObject(m, bmp);
    const Palette p = pal(); const COLORREF zc = volColor(p, g_volPct);
    HBRUSH bg = CreateSolidBrush(p.panel); FillRect(m, &rc, bg); DeleteObject(bg);
    SetBkMode(m, TRANSPARENT);
    HGDIOBJ of = SelectObject(m, g_fontBold); SetTextColor(m, p.dim);
    RECT t1{14, 8, VP_W - 96, 30}; DrawTextW(m, (L"Volume de " + g_volName).c_str(), -1, &t1, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(m, g_fontMed); SetTextColor(m, zc);
    RECT t2{VP_W - 92, 4, VP_W - 10, 34}; DrawTextW(m, (std::to_wstring(g_volPct) + L"%").c_str(), -1, &t2, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
    const int tx = volTrackX(), tw = volTrackW(), ty = volTrackY(), thx = volThumbX(g_volPct), t100 = volThumbX(vol::kDefault);
    HPEN nop = (HPEN)GetStockObject(NULL_PEN); HGDIOBJ op = SelectObject(m, nop);
    HBRUSH bt = CreateSolidBrush(p.btn); HGDIOBJ obr = SelectObject(m, bt);
    RoundRect(m, tx, ty - 3, tx + tw + 1, ty + 4, 6, 6);                       // trilho
    HBRUSH bz = CreateSolidBrush(zc); SelectObject(m, bz);
    RoundRect(m, tx, ty - 3, (thx > tx + 6 ? thx : tx + 6) + 1, ty + 4, 6, 6);  // parte preenchida
    HPEN pd = CreatePen(PS_SOLID, 1, p.dim); SelectObject(m, pd); MoveToEx(m, t100, ty - 9, nullptr); LineTo(m, t100, ty + 10);   // marca do 100
    HBRUSH bb = CreateSolidBrush(p.panel); SelectObject(m, bb); SelectObject(m, nop);
    Ellipse(m, thx - 10, ty - 10, thx + 11, ty + 11);                          // bolinha (com respiro)
    HBRUSH bth = CreateSolidBrush(g_volDrag ? zc : p.text); SelectObject(m, bth);
    Ellipse(m, thx - 8, ty - 8, thx + 9, ty + 9);
    SelectObject(m, bz); Ellipse(m, thx - 3, ty - 3, thx + 4, ty + 4);
    SelectObject(m, op); SelectObject(m, obr);
    DeleteObject(bt); DeleteObject(bz); DeleteObject(pd); DeleteObject(bb); DeleteObject(bth);
    SelectObject(m, g_font); SetTextColor(m, p.dim);
    RECT l0{tx - 4, ty + 14, tx + 30, ty + 30}; DrawTextW(m, L"0", -1, &l0, DT_SINGLELINE | DT_NOPREFIX);
    RECT l1{t100 - 40, ty + 14, t100 + 40, ty + 30}; DrawTextW(m, L"100", -1, &l1, DT_SINGLELINE | DT_CENTER | DT_NOPREFIX);
    RECT l2{tx + tw - 40, ty + 14, tx + tw + 4, ty + 30}; DrawTextW(m, L"1000", -1, &l2, DT_SINGLELINE | DT_RIGHT | DT_NOPREFIX);
    SetTextColor(m, zc);
    std::wstring zn = W(vol::zoneName(vol::zoneOf(g_volPct)));
    if (g_volDrag && g_volPct >= vol::kExtremeFrom && !g_volWarn.accepted) zn += L" - solte para confirmar";
    RECT z1{14, 100, VP_W - 116, 120}; DrawTextW(m, zn.c_str(), -1, &z1, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SetTextColor(m, p.accent);
    RECT z2{VP_W - 112, 100, VP_W - 10, 120}; DrawTextW(m, L"Restaurar 100", -1, &z2, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
    SelectObject(m, of);
    BitBlt(dc, 0, 0, rc.right, rc.bottom, m, 0, 0, SRCCOPY);
    SelectObject(m, ob); DeleteObject(bmp); DeleteDC(m);
    EndPaint(h, &ps);
}
static LRESULT CALLBACK VolProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: volPaint(h); return 0;
    case WM_LBUTTONDOWN: {
        const int x = int(short(LOWORD(l))), y = int(short(HIWORD(l)));
        if (x >= VP_W - 112 && y >= 100 && y < 120) { volSet(h, vol::kDefault); volCommit(h); return 0; }     // restaurar 100
        if (y >= volTrackY() - 16 && y <= volTrackY() + 16) { g_volDrag = true; SetCapture(h); volSet(h, volFromX(x)); }
        return 0; }
    case WM_MOUSEMOVE:
        if (g_volDrag) volSet(h, volFromX(int(short(LOWORD(l)))));
        return 0;
    case WM_LBUTTONUP:
        if (g_volDrag) { g_volDrag = false; ReleaseCapture(); volCommit(h); }
        return 0;
    case WM_CAPTURECHANGED: if (g_volDrag) { g_volDrag = false; InvalidateRect(h, nullptr, FALSE); } return 0;
    case WM_KEYDOWN: {
        int d = 0;
        switch (w) {
        case VK_ESCAPE: case VK_RETURN: DestroyWindow(h); return 0;
        case VK_LEFT: d = -1; break; case VK_RIGHT: d = 1; break;
        case VK_DOWN: d = -10; break; case VK_UP: d = 10; break;
        case VK_NEXT: d = -50; break; case VK_PRIOR: d = 50; break;
        case VK_HOME: volSet(h, 0); volCommit(h); return 0;
        }
        if (d) { volSet(h, g_volPct + d); volCommit(h); }
        return 0; }
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && !g_volModal && !g_volDrag) DestroyWindow(h);       // clicou fora: fecha
        return 0;
    case WM_DESTROY:
        if (g_volWarn.needsConfirm(g_volPct)) { g_volPct = g_volPrev; volApply(g_volPct); }  // fechou sem confirmar o aviso: volta ao anterior
        g_volWnd = nullptr; g_volDrag = false;
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

static void enterRoom()
{
    const bool host = g_session->role() == Session::Host;
    g_inRoom = true;
    setText(ID_ROOMTITLE, L"ROOM ID:  " + W(g_session->roomId()));
    if (host)
        setText(ID_ROOMINFO, L"Room ID: " + W(g_session->roomId()) + L"\r\nVocê é o host. Passe o Room ID e o IP (porta " + std::to_wstring(g_session->port()) +
                             L", TCP e UDP):\r\n" + localAddresses() + L"Com Radmin VPN, use o IP que começa com 26.");
    else
        setText(ID_ROOMINFO, L"Room ID: " + W(g_session->roomId()) + L"\r\nConectado à sala.");
    ShowWindow(GetDlgItem(g_hwnd, ID_KICK), host ? SW_SHOW : SW_HIDE);
    setMute(false); setDeaf(false);
    EnableWindow(GetDlgItem(g_hwnd, ID_CREATE), TRUE); EnableWindow(GetDlgItem(g_hwnd, ID_JOIN), TRUE);
    setStatus(L"Conectado");
    g_haveBaseline = false; checkPeopleChanges();
    refreshList(true);
    g_meter = 0.f;
    if (g_page == 2) g_prevPage = 1; else showPage(1);
    applyAll();
}

static void backHome(const std::wstring &status)
{
    g_inRoom = false; g_haveBaseline = false;
    KillTimer(g_hwnd, TIMER_UI);
    g_audio->stop();
    g_listText.clear(); g_listIds.clear(); g_netSecs = -1;
    if (g_volWnd) DestroyWindow(g_volWnd);
    if (g_page == 2) g_prevPage = 0; else showPage(0);
    EnableWindow(GetDlgItem(g_hwnd, ID_CREATE), TRUE); EnableWindow(GetDlgItem(g_hwnd, ID_JOIN), TRUE);
    setStatus(status);
}
static void doLeave() { g_session->leave(); backHome(L"Desconectado"); }

static void onCreate()
{
    std::string err;
    if (!g_audio->start(&err)) { setStatus(W(err)); return; }
    int port = _wtoi(getText(ID_CPORT).c_str()), mx = _wtoi(getText(ID_CMAX).c_str());
    if (port < 1024 || port > 65535) { g_audio->stop(); setStatus(L"Porta inválida (use 1024 a 65535)."); return; }
    if (mx < 2) mx = 2;
    if (mx > 32) mx = 32;
    std::string name = U(getText(ID_NAME)); if (name.empty()) name = "Host";
    if (!g_session->createRoom(name, uint16_t(port), U(getText(ID_CPASS)), mx, &err)) { g_audio->stop(); setStatus(W(err)); return; }
    enterRoom();
}

static void onJoin()
{
    std::string addr = U(getText(ID_JADDR));
    while (!addr.empty() && addr.back() == ' ') addr.pop_back();
    while (!addr.empty() && addr.front() == ' ') addr.erase(addr.begin());
    uint16_t port = kDefaultPort;
    size_t c = addr.rfind(':');
    if (c != std::string::npos && c > 0) {
        int p = atoi(addr.c_str() + c + 1);
        if (p > 0 && p < 65536) { port = uint16_t(p); addr = addr.substr(0, c); }
    }
    if (addr.empty()) { setStatus(L"Informe o endereço (IP) do host."); return; }
    std::string room = U(getText(ID_JROOM));
    if (room.empty()) { setStatus(L"Informe o Room ID."); return; }
    std::string err;
    if (!g_audio->start(&err)) { setStatus(W(err)); return; }
    EnableWindow(GetDlgItem(g_hwnd, ID_CREATE), FALSE); EnableWindow(GetDlgItem(g_hwnd, ID_JOIN), FALSE);
    setStatus(L"Conectando a " + W(addr) + L":" + std::to_wstring(port) + L" ...");
    std::string name = U(getText(ID_NAME)); if (name.empty()) name = "Jogador";
    g_session->joinRoom(name, addr, port, room, U(getText(ID_JPASS)));
}

// ---------------------------------------------------------------- ações dos atalhos
static void doAction(int a)
{
    switch (a) {
    case A_Mute:   if (!g_inRoom) return; setMute(!g_muted); notify(g_muted ? L"Microfone mutado" : L"Microfone ativado"); break;
    case A_Deafen: if (!g_inRoom) return; setDeaf(!g_deaf); notify(g_deaf ? L"Áudio desativado" : L"Áudio ativado"); break;
    case A_Window: if (windowShown()) hideWindow(); else showWindow(); break;
    case A_Noise:
        g_cfg.noise = !g_cfg.noise; saveConfig(); applyAll(); syncSettingsUi();
        notify(g_cfg.noise ? L"Supressão de ruído ligada" : L"Supressão de ruído desligada"); break;
    case A_Leave:  if (!g_inRoom) return; doLeave(); notify(L"Você saiu da sala"); break;
    }
}

// ---------------------------------------------------------------- tela de configurações
static void setMsg(const std::wstring &s) { setText(ID_SET_MSG, s); }

static void setHotkeyCtl(int a)
{
    const Key &k = g_cfg.keys[a];
    BYTE f = BYTE((k.mods & kModShift ? HOTKEYF_SHIFT : 0) | (k.mods & kModCtrl ? HOTKEYF_CONTROL : 0) | (k.mods & kModAlt ? HOTKEYF_ALT : 0));
    g_syncing = true;
    SendMessageW(GetDlgItem(g_hwnd, ID_HK_BASE + a), HKM_SETHOTKEY, MAKEWORD(k.vk, f), 0);
    g_syncing = false;
}

static void syncSettingsUi()
{
    g_syncing = true;
    CheckRadioButton(g_hwnd, ID_P_UL, ID_P_NORMAL, ID_P_UL + g_cfg.profile);
    CheckRadioButton(g_hwnd, ID_T_BW, ID_T_MIX, ID_T_BW + g_cfg.theme);
    for (int i = 0; i < 4; ++i) InvalidateRect(GetDlgItem(g_hwnd, ID_TAB0 + i), nullptr, TRUE);
    const bool ul = g_cfg.profile == UltraLite;
    setChecked(ID_M_ANIM, g_cfg.animationsOn()); setChecked(ID_M_FX, g_cfg.effectsOn());
    EnableWindow(GetDlgItem(g_hwnd, ID_M_ANIM), !ul); EnableWindow(GetDlgItem(g_hwnd, ID_M_FX), !ul);
    setChecked(ID_M_AUTO, g_cfg.autostart); setChecked(ID_M_TRAY, g_cfg.tray);
    setChecked(ID_M_NOTIFY, g_cfg.notifications); setChecked(ID_M_NOISE, g_cfg.noise); setChecked(ID_M_UPD, g_cfg.autoUpdate);
    g_syncing = false;
    for (int a = 0; a < A_Count; ++a) setHotkeyCtl(a);

    wchar_t b[400];
    swprintf(b, 400, L"Neste perfil: a tela atualiza a cada %d ms; voz em %d kbps (complexidade %d); medidor do microfone %ls; %ls",
             g_cfg.uiIntervalMs(), g_cfg.opusBitrate() / 1000, g_cfg.opusComplexity(), g_cfg.showMeter() ? L"ligado" : L"oculto",
             g_cfg.trimMemory() ? L"memória liberada a cada 30 s." : L"sem limpeza periódica de memória.");
    setText(ID_P_SUMMARY, b);
    const bool first = !g_cfg.setupDone;
    setText(ID_SET_TITLE, first ? L"Configuração inicial" : L"Configurações");
    setText(ID_SET_SUB, first ? L"Escolha como o Grouvi vai funcionar. Tudo pode ser mudado depois em Configurações."
                              : L"As mudanças valem na hora e ficam salvas neste computador.");
    setText(ID_SET_DONE, first ? L"Começar" : L"Voltar");
    std::wstring bad;
    for (int a = 0; a < A_Count; ++a) if (!g_cfg.keys[a].empty() && !g_hkOk[a]) bad += std::wstring(bad.empty() ? L"" : L"; ") + W(actionName(a));
    setMsg(bad.empty() ? L"" : L"Atalho(s) indisponível(is), em uso por outro programa: " + bad);
}

static void onProfile(int p)
{
    g_cfg.applyProfileDefaults(p);               // o perfil define o padrão de animações, efeitos e supressão de ruído
    saveConfig(); applyAll(); syncSettingsUi();
    refreshList(true);
}

static void onTheme(int t)
{
    g_cfg.theme = t; saveConfig(); applyTheme();
}

static void onModule(int id)
{
    const bool on = isChecked(id);
    switch (id) {
    case ID_M_ANIM:   g_cfg.animations = on; break;
    case ID_M_FX:     g_cfg.effects = on; break;
    case ID_M_AUTO:   g_cfg.autostart = on; break;
    case ID_M_TRAY:   g_cfg.tray = on; if (!on) removeTray(); break;
    case ID_M_NOTIFY: g_cfg.notifications = on; break;
    case ID_M_NOISE:  g_cfg.noise = on; break;
    case ID_M_UPD:    g_cfg.autoUpdate = on; g_upd.start(on); break;
    }
    saveConfig(); applyAll();
    if (id == ID_M_FX) { applyMeterStyle(); refreshList(true); }
}

static void onHotkeyChange(int a)
{
    if (g_syncing) return;
    const LRESULT r = SendMessageW(GetDlgItem(g_hwnd, ID_HK_BASE + a), HKM_GETHOTKEY, 0, 0);
    const BYTE vk = LOBYTE(r), f = HIBYTE(r);
    if (vk == 0) return;                          // só modificadores apertados até agora: espera a tecla principal
    Key k; k.vk = vk;
    k.mods = uint8_t((f & HOTKEYF_SHIFT ? kModShift : 0) | (f & HOTKEYF_CONTROL ? kModCtrl : 0) | (f & HOTKEYF_ALT ? kModAlt : 0));
    if (k == g_cfg.keys[a]) return;
    if (!keyAllowed(k)) { setMsg(L"Use duas teclas de modificação (ex.: Ctrl+Shift+M) ou uma tecla F1–F24, para não atrapalhar a digitação."); setHotkeyCtl(a); return; }
    const int cf = findConflict(g_cfg, a, k);
    if (cf >= 0) { setMsg(L"Essa combinação já é usada em: " + W(actionName(cf))); setHotkeyCtl(a); return; }
    const Key old = g_cfg.keys[a];
    UnregisterHotKey(g_hwnd, 1 + a);
    if (!RegisterHotKey(g_hwnd, 1 + a, UINT(k.mods) | MOD_NOREPEAT, k.vk)) {
        if (!old.empty()) RegisterHotKey(g_hwnd, 1 + a, UINT(old.mods) | MOD_NOREPEAT, old.vk);
        setMsg(L"Essa combinação está em uso por outro programa ou é reservada pelo Windows."); setHotkeyCtl(a); return;
    }
    g_cfg.keys[a] = k; g_hkOk[a] = true; saveConfig();
    setMsg(L"Atalho salvo.");
}

static void onHotkeyClear(int a)
{
    UnregisterHotKey(g_hwnd, 1 + a);
    g_cfg.keys[a] = Key{}; g_hkOk[a] = true; saveConfig(); setHotkeyCtl(a); setMsg(L"Atalho removido.");
}

static void onHotkeyReset()
{
    Config d = Config::defaults();
    for (int a = 0; a < A_Count; ++a) g_cfg.keys[a] = d.keys[a];
    saveConfig(); registerHotkeys(); syncSettingsUi();
}

static void onSettingsDone()
{
    if (!g_cfg.setupDone) { g_cfg.setupDone = true; saveConfig(); }
    showPage(g_prevPage == 2 ? 0 : g_prevPage);
}

// ---------------------------------------------------------------- construção da interface
static void buildUi()
{
    NONCLIENTMETRICSW ncm{}; ncm.cbSize = sizeof ncm;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW big = ncm.lfMessageFont; big.lfHeight = -28; big.lfWeight = FW_BOLD;
    g_fontBig = CreateFontIndirectW(&big);
    LOGFONTW med = ncm.lfMessageFont; med.lfHeight = -21; med.lfWeight = FW_BOLD;
    g_fontMed = CreateFontIndirectW(&med);
    LOGFONTW bold = ncm.lfMessageFont; bold.lfWeight = FW_BOLD;
    g_fontBold = CreateFontIndirectW(&bold);
    g_icon16 = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(100), IMAGE_ICON,
                                 GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);

    // ---- tela inicial ----
    HWND logo = mk(L"STATIC", L"", SS_ICON, 14, 8, 48, 48, 0, g_home);
    SendMessageW(logo, STM_SETIMAGE, IMAGE_ICON,
                 (LPARAM)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(100), IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
    HWND t = mk(L"STATIC", L"GROUVI", 0, 70, 8, 300, 36, 0, g_home); SendMessageW(t, WM_SETFONT, (WPARAM)g_fontBig, TRUE);
    mk(L"STATIC", L"JUST VOICE. NOTHING ELSE.", 0, 72, 44, 300, 16, 0, g_home);
    mk(L"STATIC", L"Seu nome:", 0, 16, 72, 90, 18, 0, g_home);
    wchar_t user[128] = L"Jogador"; DWORD un = 128; GetUserNameW(user, &un);
    mk(L"EDIT", user, WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 110, 69, 316, 22, ID_NAME, g_home, WS_EX_CLIENTEDGE);
    SendMessageW(GetDlgItem(g_hwnd, ID_NAME), EM_LIMITTEXT, 32, 0);

    mk(L"BUTTON", L" Create Room ", BS_GROUPBOX, 10, 100, 424, 130, 0, g_home);
    mk(L"STATIC", L"Porta (TCP + UDP):", 0, 24, 124, 120, 18, 0, g_home);
    mk(L"EDIT", L"45000", WS_BORDER | WS_TABSTOP | ES_NUMBER, 160, 121, 70, 22, ID_CPORT, g_home, WS_EX_CLIENTEDGE);
    mk(L"STATIC", L"Máx. participantes:", 0, 250, 124, 120, 18, 0, g_home);
    mk(L"EDIT", L"8", WS_BORDER | WS_TABSTOP | ES_NUMBER, 376, 121, 44, 22, ID_CMAX, g_home, WS_EX_CLIENTEDGE);
    mk(L"STATIC", L"Senha (opcional):", 0, 24, 154, 120, 18, 0, g_home);
    mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL, 160, 151, 260, 22, ID_CPASS, g_home, WS_EX_CLIENTEDGE);
    mk(L"BUTTON", L"Create Room", WS_TABSTOP | BS_OWNERDRAW, 24, 188, 396, 28, ID_CREATE, g_home);

    mk(L"BUTTON", L" Join Room ", BS_GROUPBOX, 10, 238, 424, 160, 0, g_home);
    mk(L"STATIC", L"IP do host (ip ou ip:porta):", 0, 24, 262, 170, 18, 0, g_home);
    mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 200, 259, 220, 22, ID_JADDR, g_home, WS_EX_CLIENTEDGE);
    mk(L"STATIC", L"Room ID:", 0, 24, 292, 170, 18, 0, g_home);
    mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_UPPERCASE, 200, 289, 220, 22, ID_JROOM, g_home, WS_EX_CLIENTEDGE);
    mk(L"STATIC", L"Senha (se tiver):", 0, 24, 322, 170, 18, 0, g_home);
    mk(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL, 200, 319, 220, 22, ID_JPASS, g_home, WS_EX_CLIENTEDGE);
    mk(L"BUTTON", L"Join Room", WS_TABSTOP | BS_OWNERDRAW, 24, 354, 396, 28, ID_JOIN, g_home);

    mk(L"STATIC", L"Desconectado", SS_LEFT, 14, 410, 306, 60, ID_STATUS, g_home);
    mk(L"BUTTON", L"Configurações", WS_TABSTOP | BS_OWNERDRAW, 330, 424, 104, 28, ID_OPEN_SET, g_home);

    // ---- sala ----
    // SS_LEFTNOWORDWRAP: o "ROOM ID" nunca pode quebrar para uma segunda linha (cortada) como acontecia antes.
    HWND rt = mk(L"STATIC", L"", SS_LEFTNOWORDWRAP, 16, 12, 306, 26, ID_ROOMTITLE, g_room); SendMessageW(rt, WM_SETFONT, (WPARAM)g_fontMed, TRUE);
    mk(L"BUTTON", L"Configurações", WS_TABSTOP | BS_OWNERDRAW, 330, 12, 96, 26, ID_ROOM_SET, g_room);
    mk(L"EDIT", L"", WS_BORDER | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, 16, 46, 410, 92, ID_ROOMINFO, g_room);
    mk(L"STATIC", L"Participantes:", 0, 16, 146, 200, 16, 0, g_room);
    mk(L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
       16, 164, 410, 170, ID_LIST, g_room, WS_EX_CLIENTEDGE);
    mk(L"STATIC", L"Entrada do microfone:", 0, 16, 344, 200, 16, ID_LEVELLBL, g_room);
    HWND pb = mk(PROGRESS_CLASSW, L"", 0, 16, 362, 410, 12, ID_LEVEL, g_room);
    SendMessageW(pb, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    mk(L"BUTTON", L"Mutar microfone", WS_TABSTOP | BS_OWNERDRAW, 16, 388, 200, 30, ID_MUTE, g_room);
    mk(L"BUTTON", L"Desativar áudio", WS_TABSTOP | BS_OWNERDRAW, 226, 388, 200, 30, ID_DEAF, g_room);
    mk(L"BUTTON", L"Remover selecionado", WS_TABSTOP | BS_OWNERDRAW, 16, 430, 200, 30, ID_KICK, g_room);
    mk(L"BUTTON", L"Desconectar", WS_TABSTOP | BS_OWNERDRAW, 226, 430, 200, 30, ID_LEAVE, g_room);
    { HWND nb = mk(L"STATIC", L"", SS_CENTER, 16, 164, 410, 44, ID_NETMSG, g_netBanner); ShowWindow(nb, SW_HIDE); }   // faixa de conexão perdida (sobre a lista)

    // ---- configurações: comum ----
    HWND st = mk(L"STATIC", L"", 0, 16, 6, 410, 32, ID_SET_TITLE, g_setCommon); SendMessageW(st, WM_SETFONT, (WPARAM)g_fontBig, TRUE);
    mk(L"STATIC", L"", 0, 18, 42, 410, 30, ID_SET_SUB, g_setCommon);
    mk(L"BUTTON", L"Desempenho", WS_TABSTOP | BS_OWNERDRAW, 10, 76, 104, 26, ID_TAB0, g_setCommon);
    mk(L"BUTTON", L"Módulos", WS_TABSTOP | BS_OWNERDRAW, 116, 76, 104, 26, ID_TAB1, g_setCommon);
    mk(L"BUTTON", L"Atalhos", WS_TABSTOP | BS_OWNERDRAW, 222, 76, 104, 26, ID_TAB2, g_setCommon);
    mk(L"BUTTON", L"Aparência", WS_TABSTOP | BS_OWNERDRAW, 328, 76, 104, 26, ID_TAB3, g_setCommon);
    mk(L"BUTTON", L"Voltar", WS_TABSTOP | BS_OWNERDRAW, 324, 436, 110, 30, ID_SET_DONE, g_setCommon);

    // ---- aba Desempenho ----
    const int Y0 = 114;
    auto &p0 = g_setPage[0];
    mk(L"STATIC", L"Perfil de desempenho (controla recursos reais do app):", 0, 16, Y0, 410, 18, 0, p0);
    mk(L"BUTTON", L"Ultra Lite", WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON, 24, Y0 + 26, 300, 20, ID_P_UL, p0);
    mk(L"STATIC", L"Mínimo de RAM e CPU: sem animações, efeitos nem medidor do microfone; voz em 24 kbps; libera memória a cada 30 s.", 0, 44, Y0 + 46, 384, 34, 0, p0);
    mk(L"BUTTON", L"Lite", WS_TABSTOP | BS_AUTORADIOBUTTON, 24, Y0 + 86, 300, 20, ID_P_LITE, p0);
    mk(L"STATIC", L"Equilíbrio: animações leves, voz em 32 kbps e atualizações moderadas da tela.", 0, 44, Y0 + 106, 384, 34, 0, p0);
    mk(L"BUTTON", L"Normal", WS_TABSTOP | BS_AUTORADIOBUTTON, 24, Y0 + 146, 300, 20, ID_P_NORMAL, p0);
    mk(L"STATIC", L"Visual completo (animações e efeitos), tela atualizada mais rápido e melhor qualidade de codificação.", 0, 44, Y0 + 166, 384, 34, 0, p0);
    mk(L"STATIC", L"", 0, 16, Y0 + 214, 410, 52, ID_P_SUMMARY, p0);
    mk(L"STATIC", L"Trocar de perfil ajusta o padrão de animações, efeitos e supressão de ruído (você pode mudar na aba Módulos).", 0, 16, Y0 + 270, 410, 34, 0, p0);

    // ---- aba Módulos ----
    auto &p1 = g_setPage[1];
    struct M { int id; const wchar_t *name, *desc; };
    const M mods[] = {
        {ID_M_ANIM, L"Animações da interface", L"Medidor do microfone suave e transição ao ocultar/mostrar a janela."},
        {ID_M_FX, L"Efeitos visuais", L"Destaque verde em quem está falando e medidor colorido."},
        {ID_M_AUTO, L"Inicialização automática com o Windows", L"Abre o Grouvi junto com o Windows, já minimizado."},
        {ID_M_TRAY, L"Minimizar para a bandeja do sistema", L"Minimizar esconde a janela perto do relógio; clique no ícone para abrir."},
        {ID_M_NOTIFY, L"Notificações", L"Avisa quando alguém entra/sai e confirma seus atalhos, com o Grouvi em segundo plano."},
        {ID_M_NOISE, L"Supressão de ruído do microfone", L"Reduz ventilador, chiado e teclado em tempo real. Leve: cerca de 1% de um núcleo."},
        {ID_M_UPD, L"Atualizar automaticamente", L"Procura versão nova ao abrir e instala sozinho, mantendo suas configurações. A nova versão vale ao reabrir o Grouvi."},
    };
    for (int i = 0; i < 7; ++i) {
        const int y = Y0 + i * 44;
        mk(L"BUTTON", mods[i].name, WS_TABSTOP | BS_AUTOCHECKBOX, 24, y, 400, 20, mods[i].id, p1);
        mk(L"STATIC", mods[i].desc, 0, 44, y + 18, 384, 26, mods[i].id == ID_M_UPD ? ID_M_UPDMSG : 0, p1);
    }

    // ---- aba Aparência ----
    auto &p3 = g_setPage[3];
    mk(L"STATIC", L"Cores do Grouvi (a mudança vale na hora):", 0, 16, Y0, 410, 18, 0, p3);
    mk(L"BUTTON", L"Preto e branco", WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON, 24, Y0 + 26, 300, 20, ID_T_BW, p3);
    mk(L"STATIC", L"Fundo preto, texto branco e botões com borda branca. Contraste máximo.", 0, 44, Y0 + 46, 384, 34, 0, p3);
    mk(L"BUTTON", L"Cinza, azul e vermelho", WS_TABSTOP | BS_AUTORADIOBUTTON, 24, Y0 + 86, 300, 20, ID_T_GBR, p3);
    mk(L"STATIC", L"Fundo cinza-grafite, destaques em azul e alertas em vermelho.", 0, 44, Y0 + 106, 384, 34, 0, p3);
    mk(L"BUTTON", L"Mesclado", WS_TABSTOP | BS_AUTORADIOBUTTON, 24, Y0 + 146, 300, 20, ID_T_MIX, p3);
    mk(L"STATIC", L"Mistura tudo: fundo preto com texto branco, botões cinza, destaque azul e alertas vermelhos.", 0, 44, Y0 + 166, 384, 34, 0, p3);

    // ---- aba Atalhos ----
    auto &p2 = g_setPage[2];
    mk(L"STATIC", L"Clique no campo e aperte a combinação. Use 2 teclas de modificação (Ctrl, Shift, Alt) + uma tecla, ou F1–F24.", 0, 16, Y0, 410, 34, 0, p2);
    for (int a = 0; a < A_Count; ++a) {
        const int y = Y0 + 42 + a * 38;
        mk(L"STATIC", W(actionName(a)).c_str(), 0, 24, y + 4, 176, 32, 0, p2);
        mk(HOTKEY_CLASSW, L"", WS_TABSTOP, 204, y, 150, 24, ID_HK_BASE + a, p2, WS_EX_CLIENTEDGE);
        mk(L"BUTTON", L"Limpar", WS_TABSTOP | BS_OWNERDRAW, 362, y, 64, 24, ID_HKCLR_BASE + a, p2);
    }
    mk(L"BUTTON", L"Restaurar padrões", WS_TABSTOP | BS_OWNERDRAW, 24, Y0 + 42 + 5 * 38 + 4, 160, 26, ID_HK_RESET, p2);
    mk(L"STATIC", L"", 0, 16, Y0 + 42 + 5 * 38 + 38, 410, 44, ID_SET_MSG, p2);
}

// ---------------------------------------------------------------- janela
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == g_wmTaskbar && m != 0) {                          // o Explorer reiniciou: recria o ícone da bandeja
        g_trayAdded = false;
        if (g_cfg.tray) addTray();
        return 0;
    }
    switch (m) {
    case WM_CREATE: g_hwnd = h; buildUi(); return 0;
    case WM_MEASUREITEM: {
        auto *mi = reinterpret_cast<MEASUREITEMSTRUCT *>(l);
        if (mi->CtlID == ID_LIST) { mi->itemHeight = 20; return TRUE; }
        break; }
    case WM_ERASEBKGND:
        if (g_brBg) { RECT rc; GetClientRect(h, &rc); FillRect(HDC(w), &rc, g_brBg); return 1; }
        break;
    case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN: {
        if (GetDlgCtrlID(HWND(l)) == ID_NETMSG) {                      // faixa de conexão perdida: fundo de alerta
            static HBRUSH br = nullptr; static COLORREF last = CLR_INVALID;
            const COLORREF dg = pal().danger;
            if (dg != last) { if (br) DeleteObject(br); br = CreateSolidBrush(dg); last = dg; }
            SetTextColor(HDC(w), RGB(255, 255, 255)); SetBkColor(HDC(w), dg);
            return LRESULT(br);
        }
        const Palette p = pal(); const bool inPanel = GetDlgCtrlID(HWND(l)) == ID_ROOMINFO;
        SetTextColor(HDC(w), p.text); SetBkColor(HDC(w), inPanel ? p.panel : p.bg);
        return LRESULT(inPanel ? g_brPanel : g_brBg); }
    case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: {
        const Palette p = pal();
        SetTextColor(HDC(w), p.text); SetBkColor(HDC(w), p.panel);
        return LRESULT(g_brPanel); }
    case WM_DRAWITEM: {
        auto *d = reinterpret_cast<DRAWITEMSTRUCT *>(l);
        if (d->CtlType == ODT_BUTTON) {
            const Palette p = pal(); const int id = int(d->CtlID);
            const bool pressed = (d->itemState & ODS_SELECTED) != 0, dis = (d->itemState & ODS_DISABLED) != 0, focus = (d->itemState & ODS_FOCUS) != 0;
            const bool isTab = id >= ID_TAB0 && id <= ID_TAB3, isState = id == ID_MUTE || id == ID_DEAF;
            const bool toggled = (isTab && id - ID_TAB0 == g_curTab) || (id == ID_MUTE && g_muted) || (id == ID_DEAF && g_deaf);
            const bool danger = id == ID_LEAVE || id == ID_KICK;
            COLORREF bg = p.btn, fg = p.text, bd = p.border;
            if (id == ID_CREATE || id == ID_JOIN || id == ID_SET_DONE) bd = p.accent;
            if (danger) { bd = p.danger; if (g_cfg.theme != 0) fg = p.danger; }
            if (toggled) {
                if (isState && g_cfg.theme != 0) { bg = p.danger; fg = RGB(255, 255, 255); bd = p.danger; }
                else { bg = p.sel; fg = p.selText; bd = p.sel; }
            }
            if (pressed) bg = toggled ? lighten(bg, 20) : lighten(p.btn, 28);
            if (dis) fg = p.dim;
            HBRUSH br = CreateSolidBrush(bg), brd = CreateSolidBrush(bd);
            FillRect(d->hDC, &d->rcItem, br); FrameRect(d->hDC, &d->rcItem, brd);
            DeleteObject(br); DeleteObject(brd);
            wchar_t txt[128] = {}; GetWindowTextW(d->hwndItem, txt, 128);
            HGDIOBJ old = SelectObject(d->hDC, g_font);
            SetBkMode(d->hDC, TRANSPARENT); SetTextColor(d->hDC, fg);
            RECT r = d->rcItem; if (pressed) OffsetRect(&r, 1, 1);
            DrawTextW(d->hDC, txt, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
            SelectObject(d->hDC, old);
            if (focus) { RECT f = d->rcItem; InflateRect(&f, -3, -3); DrawFocusRect(d->hDC, &f); }
            return TRUE;
        }
        if (d->CtlID != ID_LIST) break;
        if (d->itemID == UINT(-1)) return TRUE;
        wchar_t buf[256] = {};
        SendMessageW(d->hwndItem, LB_GETTEXT, d->itemID, (LPARAM)buf);
        const bool sel = (d->itemState & ODS_SELECTED) != 0, speak = buf[0] == 0x25CF, fx = g_cfg.effectsOn();
        const Palette p = pal();
        HBRUSH rowBr = CreateSolidBrush(sel ? p.sel : p.panel);
        FillRect(d->hDC, &d->rcItem, rowBr); DeleteObject(rowBr);
        SetBkMode(d->hDC, TRANSPARENT);
        SetTextColor(d->hDC, sel ? p.selText : (speak && fx ? p.speak : p.text));
        HGDIOBJ old = SelectObject(d->hDC, (speak && fx) ? g_fontBold : g_font);
        RECT r = d->rcItem; r.left += 6;
        DrawTextW(d->hDC, buf, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        SelectObject(d->hDC, old);
        if (d->itemState & ODS_FOCUS) DrawFocusRect(d->hDC, &d->rcItem);
        return TRUE; }
    case WM_CONTEXTMENU:
        if (HWND(w) == GetDlgItem(h, ID_LIST) && g_session->role() != Session::None)
            showVolumeMenu(int(short(LOWORD(l))), int(short(HIWORD(l))));
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(w), code = HIWORD(w);
        if (id >= ID_HK_BASE && id < ID_HK_BASE + A_Count) { if (code == EN_CHANGE) onHotkeyChange(id - ID_HK_BASE); return 0; }
        if (code != BN_CLICKED) return 0;
        if (g_syncing) return 0;
        if (id >= ID_HKCLR_BASE && id < ID_HKCLR_BASE + A_Count) { onHotkeyClear(id - ID_HKCLR_BASE); return 0; }
        switch (id) {
        case ID_CREATE: onCreate(); break;
        case ID_JOIN: onJoin(); break;
        case ID_OPEN_SET: case ID_ROOM_SET: openSettings(); break;
        case ID_LEAVE: doLeave(); break;
        case ID_MUTE: setMute(!g_muted); break;
        case ID_DEAF: setDeaf(!g_deaf); break;
        case ID_KICK: {
            int sel = int(SendMessageW(GetDlgItem(h, ID_LIST), LB_GETCURSEL, 0, 0));
            if (sel >= 0 && sel < int(g_listIds.size()) && g_listIds[sel] != 0) g_session->kick(uint8_t(g_listIds[sel]));
            break; }
        case ID_TAB0: case ID_TAB1: case ID_TAB2: case ID_TAB3: g_curTab = id - ID_TAB0; showPage(2); break;
        case ID_T_BW: case ID_T_GBR: case ID_T_MIX: onTheme(id - ID_T_BW); break;
        case ID_P_UL: case ID_P_LITE: case ID_P_NORMAL: onProfile(id - ID_P_UL); break;
        case ID_M_ANIM: case ID_M_FX: case ID_M_AUTO: case ID_M_TRAY: case ID_M_NOTIFY: case ID_M_NOISE: case ID_M_UPD: onModule(id); break;
        case ID_HK_RESET: onHotkeyReset(); break;
        case ID_SET_DONE: onSettingsDone(); break;
        case ID_TRAY_OPEN: showWindow(); break;
        case ID_TRAY_MUTE: doAction(A_Mute); break;
        case ID_TRAY_EXIT: PostMessageW(h, WM_CLOSE, 0, 0); break;
        }
        return 0; }
    case WM_HOTKEY:
        if (w >= 1 && w <= WPARAM(A_Count)) doAction(int(w) - 1);
        return 0;
    case WM_TRAY:
        if (l == WM_LBUTTONUP || l == WM_LBUTTONDBLCLK) showWindow();
        else if (l == WM_RBUTTONUP) {
            POINT pt; GetCursorPos(&pt);
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN, L"Abrir Grouvi");
            if (g_inRoom) AppendMenuW(menu, MF_STRING | (g_muted ? MF_CHECKED : 0), ID_TRAY_MUTE, L"Mutar microfone");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Sair");
            SetForegroundWindow(h);
            TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, h, nullptr);
            PostMessageW(h, WM_NULL, 0, 0);
            DestroyMenu(menu);
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((w & 0xFFF0) == SC_MINIMIZE && g_cfg.tray) { hideWindow(); return 0; }
        break;
    case WM_GRV_EVENT: {
        auto *txt = reinterpret_cast<std::wstring *>(l);
        switch (Session::EventType(w)) {
        case Session::EvJoined: enterRoom(); break;
        case Session::EvParticipants: if (g_session->role() != Session::None) { refreshList(true); checkPeopleChanges(); } break;
        case Session::EvConnectionLost: g_netSecs = _wtoi(txt->c_str()); updateNetBanner(); notify(L"Conexão perdida. Aguardando sua internet retornar..."); break;
        case Session::EvReconnecting: g_netSecs = _wtoi(txt->c_str()); updateNetBanner(); break;
        case Session::EvReconnected: g_netSecs = -1; updateNetBanner(); notify(L"Conexão restabelecida"); if (g_session->role() != Session::None) refreshList(true); break;
        case Session::EvDisconnected:
            if (g_inRoom) notify(L"Desconectado: " + *txt);
            backHome(*txt); break;
        }
        delete txt;
        return 0; }
    case WM_GRV_UPDATE:
        if (g_upd.takeChanged()) {
            const Updater::Info s = g_upd.status();
            std::wstring msg = W(s.message);
            if (s.outcome == UpdateResult::Available) msg += L" Ative \"Atualizar automaticamente\" em Configurações para instalar.";
            setText(ID_M_UPDMSG, msg);
            if (!g_inRoom && g_page == 0) setStatus(msg);
            notify(s.outcome == UpdateResult::Installed ? L"Atualização instalada: reinicie o Grouvi" : L"Nova versão do Grouvi disponível");
        }
        return 0;
    case WM_TIMER:
        if (w == TIMER_UI) {
            if (g_page == 1) {
                if (g_cfg.showMeter()) {
                    const float lv = g_audio->inputLevel();
                    if (g_cfg.animationsOn()) g_meter = lv > g_meter ? lv : (g_meter - 0.07f * float(g_cfg.uiIntervalMs()) / 100.f > 0.f ? g_meter - 0.07f * float(g_cfg.uiIntervalMs()) / 100.f : 0.f);
                    else g_meter = lv;
                    HWND pb = GetDlgItem(h, ID_LEVEL);
                    SendMessageW(pb, PBM_SETPOS, int(g_meter * 100), 0);
                    if (g_cfg.effectsOn()) {                       // acima de 85%: cor de alerta do tema
                        const int band = g_meter > 0.85f ? 2 : 0;
                        if (band != g_meterBand) {
                            g_meterBand = band;
                            SendMessageW(pb, PBM_SETBARCOLOR, 0, band == 2 ? pal().danger : pal().accent);
                        }
                    }
                }
                refreshList(false);
            }
        } else if (w == TIMER_TRIM) {
            trimMemory();
        } else if (w == TIMER_TRAYRM) {
            KillTimer(h, TIMER_TRAYRM);
            if (!g_cfg.tray) removeTray();
        }
        return 0;
    case WM_CLOSE:
        g_session->leave(); g_audio->stop(); removeTray();
        for (int a = 0; a < A_Count; ++a) UnregisterHotKey(h, 1 + a);
        DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int show)
{
    if (cmdLine && wcsstr(cmdLine, L"--version")) return 0;      // usado pelo atualizador para testar o arquivo novo
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES | ICC_HOTKEY_CLASS};
    InitCommonControlsEx(&ic);
    netInit();
    loadConfig();

    AudioEngine audio; Session session(&audio);
    g_audio = &audio; g_session = &session;
    session.setEventHandler([](Session::EventType t, const std::string &s) {
        PostMessageW(g_hwnd, WM_GRV_EVENT, WPARAM(t), (LPARAM) new std::wstring(W(s)));
    });
    g_wmTaskbar = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSW wc{}; wc.lpfnWndProc = WndProc; wc.hInstance = inst; wc.lpszClassName = L"GrouviWnd";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(100), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
    RegisterClassW(&wc);
    { WNDCLASSW vc{}; vc.lpfnWndProc = VolProc; vc.hInstance = inst; vc.lpszClassName = L"GrouviVol"; vc.hCursor = LoadCursor(nullptr, IDC_ARROW); RegisterClassW(&vc); }   // janelinha do slider de volume
    RECT r{0, 0, 444, 478};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;     // janela de tamanho fixo
    AdjustWindowRect(&r, style, FALSE);
    HWND hw = CreateWindowW(L"GrouviWnd", L"GROUVI — JUST VOICE. NOTHING ELSE.", style, CW_USEDEFAULT, CW_USEDEFAULT,
                            r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    SendMessageW(hw, WM_SETICON, ICON_SMALL, (LPARAM)g_icon16);

    const bool first = !g_cfg.setupDone;
    registerHotkeys();
    showPage(0);
    applyTheme();
    if (first) openSettings();                    // primeira abertura: tela de configuração inicial
    applyAll();
    if (g_cfg.autostart) syncAutostart();         // mantém o caminho correto se a pasta mudou de lugar

    const bool startMin = !first && cmdLine && wcsstr(cmdLine, L"--minimizado") != nullptr;
    if (startMin && g_cfg.tray) { addTray(); }                                  // inicia só na bandeja
    else if (startMin) ShowWindow(hw, SW_SHOWMINNOACTIVE);
    else ShowWindow(hw, show);

    plat::cleanupOld(plat::exePath());                                          // restos da atualização anterior
    g_upd.setOnChange([] { PostMessageW(g_hwnd, WM_GRV_UPDATE, 0, 0); });
    g_upd.start(g_cfg.autoUpdate);                                              // verifica ao iniciar e a cada 6 h (em segundo plano)

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hw, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    return int(msg.wParam);
}
