// GROUVI - interface nativa Linux (X11: Xlib + Xft). Sem GTK/Qt: poucos MB de RAM, 0% de CPU parado.
// Mesmas telas do Windows: inicial, sala, configurações (também usada na configuração inicial).
// Widgets desenhados à mão num único pixmap; o laço de eventos só acorda quando há evento ou timer.
#include "audio_engine.h"
#include "session.h"
#include "config.h"
#include "updater.h"
#include "updater_platform.h"
#include "version.h"
#include <algorithm>
#include <cstdlib>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <X11/Xft/Xft.h>
#undef None      // conflita com Session::None
#include <poll.h>
#include <unistd.h>
#include <malloc.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <pwd.h>
#include <signal.h>
#include <sys/stat.h>
#include <clocale>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

using namespace grv;

enum {
    ID_NAME = 100, ID_CPORT, ID_CMAX, ID_CPASS, ID_CREATE, ID_JADDR, ID_JROOM, ID_JPASS, ID_JOIN, ID_STATUS, ID_OPEN_SET,
    ID_ROOMTITLE, ID_ROOMINFO, ID_LIST, ID_LEVEL, ID_LEVELLBL, ID_MUTE, ID_DEAF, ID_KICK, ID_LEAVE, ID_ROOM_SET, ID_COPY,
    ID_SET_TITLE = 200, ID_SET_SUB, ID_TAB0, ID_TAB1, ID_TAB2, ID_TAB3,
    ID_P_UL = 210, ID_P_LITE, ID_P_NORMAL, ID_P_SUMMARY,
    ID_M_ANIM = 220, ID_M_FX, ID_M_AUTO, ID_M_NOTIFY, ID_M_NOISE, ID_M_UPD, ID_M_UPDMSG,
    ID_HK_RESET = 240, ID_SET_MSG, ID_SET_DONE,
    ID_T_BW = 250, ID_T_GBR, ID_T_MIX,
    ID_HK_BASE = 300, ID_HKCLR_BASE = 310
};
constexpr int WIN_W = 444, WIN_H = 478;

// ---------------------------------------------------------------- cores e temas
struct C { uint8_t r, g, b; };
struct Palette { C bg, panel, text, dim, btn, border, sel, selText, accent, danger, speak; };
static Config g_cfg;
static Palette pal()
{
    switch (g_cfg.theme) {
    case 0:
        return {{0, 0, 0}, {18, 18, 18}, {255, 255, 255}, {160, 160, 160}, {0, 0, 0}, {255, 255, 255},
                {255, 255, 255}, {0, 0, 0}, {255, 255, 255}, {255, 255, 255}, {255, 255, 255}};
    case 2:
        return {{0, 0, 0}, {20, 22, 26}, {255, 255, 255}, {154, 163, 173}, {38, 43, 51}, {70, 80, 95},
                {45, 108, 223}, {255, 255, 255}, {45, 108, 223}, {214, 69, 69}, {214, 69, 69}};
    default:
        return {{43, 47, 54}, {31, 35, 41}, {230, 232, 234}, {154, 163, 173}, {58, 67, 80}, {86, 96, 112},
                {45, 108, 223}, {255, 255, 255}, {45, 108, 223}, {214, 69, 69}, {45, 108, 223}};
    }
}
static C lighten(C c, int d) { auto f = [d](int v) { return uint8_t(v + d > 255 ? 255 : v + d); }; return {f(c.r), f(c.g), f(c.b)}; }

// ---------------------------------------------------------------- X11
static Display *dpy; static Window win, root; static int scr; static Visual *vis; static Colormap cmap; static int depth;
static Pixmap pix; static GC gc; static XftDraw *xd; static XftFont *fonts[3];     // 0 normal, 1 grande, 2 média; negrito = fonts[3]
static XftFont *fontBold;
static XIM xim; static XIC xic;
static Atom aDelete, aUtf8, aClip, aTargets, aProp, aActive, aWmName, aIcon;
static bool g_visible = true, g_focus = true, g_dirty = true, g_quit = false;
static int g_wake[2];
static std::map<unsigned, XftColor> g_xc;

static unsigned long pixel(C c)
{
    return ((unsigned long)c.r * vis->red_mask / 255 & vis->red_mask) | ((unsigned long)c.g * vis->green_mask / 255 & vis->green_mask) |
           ((unsigned long)c.b * vis->blue_mask / 255 & vis->blue_mask);
}
static XftColor *xcol(C c)
{
    const unsigned k = (c.r << 16) | (c.g << 8) | c.b;
    auto it = g_xc.find(k);
    if (it != g_xc.end()) return &it->second;
    XRenderColor rc{uint16_t(c.r * 257), uint16_t(c.g * 257), uint16_t(c.b * 257), 0xffff};
    XftColor xc; XftColorAllocValue(dpy, vis, cmap, &rc, &xc);
    return &(g_xc[k] = xc);
}
static void fillR(int x, int y, int w, int h, C c) { XSetForeground(dpy, gc, pixel(c)); XFillRectangle(dpy, pix, gc, x, y, w, h); }
static void frameR(int x, int y, int w, int h, C c) { XSetForeground(dpy, gc, pixel(c)); XDrawRectangle(dpy, pix, gc, x, y, w - 1, h - 1); }
static XftFont *F(int f) { return f == 3 ? fontBold : fonts[f]; }
static int textW(const std::string &s, int f)
{
    XGlyphInfo gi; XftTextExtentsUtf8(dpy, F(f), (const FcChar8 *)s.data(), int(s.size()), &gi); return gi.xOff;
}
// Desenha texto dentro do retângulo (recortado). align: 0 esquerda, 1 centro. vc: centraliza na vertical.
static void drawText(int x, int y, int w, int h, const std::string &s, int f, C col, int align = 0, bool vc = true, int dx = 0)
{
    if (s.empty()) return;
    XftFont *ft = F(f);
    const int tw = textW(s, f);
    int tx = x + (align == 1 ? (w - tw) / 2 : 0) + dx;
    int ty = vc ? y + (h - (ft->ascent + ft->descent)) / 2 + ft->ascent : y + ft->ascent;
    XRectangle r{short(x), short(y), (unsigned short)w, (unsigned short)h};
    XftDrawSetClipRectangles(xd, 0, 0, &r, 1);
    XftDrawStringUtf8(xd, xcol(col), ft, tx, ty, (const FcChar8 *)s.data(), int(s.size()));
    XftDrawSetClip(xd, nullptr);
}
static std::vector<std::string> wrapLines(const std::string &s, int w, int f)
{
    std::vector<std::string> out; size_t pos = 0;
    while (pos <= s.size()) {
        size_t e = s.find('\n', pos); if (e == std::string::npos) e = s.size();
        std::string para = s.substr(pos, e - pos), line;
        size_t p = 0;
        while (p < para.size()) {
            size_t sp = para.find(' ', p); if (sp == std::string::npos) sp = para.size();
            std::string trial = line.empty() ? para.substr(p, sp - p) : line + " " + para.substr(p, sp - p);
            if (!line.empty() && textW(trial, f) > w) { out.push_back(line); line = para.substr(p, sp - p); }
            else line = trial;
            p = sp + 1;
        }
        out.push_back(line);
        pos = e + 1;
    }
    return out;
}

// ---------------------------------------------------------------- widgets
enum Kind { K_LABEL, K_EDIT, K_BUTTON, K_CHECK, K_RADIO, K_GROUP, K_PROGRESS, K_LIST, K_HOTKEY, K_INFO };
struct Wd {
    Kind k; int id, x, y, w, h; std::string text; int page; int font = 0;
    bool pass = false, num = false, upper = false, checked = false, enabled = true, hidden = false;
    int maxlen = 0; size_t cur = 0; int scroll = 0; int value = 0;
};
static std::vector<Wd> g_w;
static int g_page = 0, g_prevPage = 0, g_curTab = 0, g_focusId = -1, g_pressId = -1, g_volTarget = -1;
static bool g_inRoom = false, g_muted = false, g_deaf = false, g_haveBaseline = false;
static bool g_hkOk[A_Count];
static float g_meter = 0.f; static int g_meterBand = -1;
static std::vector<std::string> g_listText; static std::vector<int> g_listIds; static int g_sel = -1, g_listScroll = 0;
static std::map<int, std::string> g_prevPeople;
static AudioEngine *g_audio; static Session *g_session; static std::string g_cfgPath;
static Updater g_upd;
static bool g_menuOpen = false; static int g_menuX, g_menuY; static std::string g_menuName;
// controle de volume (slider) 0..1000 e estado da conexão
static vol::Warning g_volWarn;
static bool g_volDrag = false, g_volConfirm = false;
static int g_volPct = vol::kDefault, g_volPrev = vol::kDefault;    // valor na barra / último valor confirmado
static int g_netSecs = -1;                                          // >= 0: conexão perdida, segundos restantes
constexpr int VP_W = 292, VP_H = 128, VP_CH = 216;                  // painel normal / painel de confirmação
static std::string g_clipOut;

static Wd *W(int id) { for (auto &w : g_w) if (w.id == id) return &w; return nullptr; }
static Wd &mk(Kind k, int page, int x, int y, int w, int h, const std::string &text = "", int id = 0, int font = 0)
{
    Wd d; d.k = k; d.page = page; d.x = x; d.y = y; d.w = w; d.h = h; d.text = text; d.id = id; d.font = font;
    g_w.push_back(d); return g_w.back();
}
static bool visible(const Wd &w)
{
    if (w.hidden) return false;
    if (w.page < 2) return g_page == w.page;
    if (w.page == 2) return g_page == 2;
    return g_page == 2 && g_curTab == w.page - 10;
}
static std::string getText(int id) { Wd *w = W(id); return w ? w->text : ""; }
static void setText(int id, const std::string &s) { if (Wd *w = W(id)) { w->text = s; if (w->cur > s.size()) w->cur = s.size(); g_dirty = true; } }
static void setStatus(const std::string &s) { setText(ID_STATUS, s); }
static bool isChecked(int id) { Wd *w = W(id); return w && w->checked; }
static void setChecked(int id, bool on) { if (Wd *w = W(id)) { w->checked = on; g_dirty = true; } }
static void setEnabled(int id, bool on) { if (Wd *w = W(id)) { w->enabled = on; g_dirty = true; } }
static void setHidden(int id, bool h) { if (Wd *w = W(id)) { w->hidden = h; g_dirty = true; } }

// ---------------------------------------------------------------- util
static void trimMemory() { malloc_trim(0); }
static std::string homeDir()
{
    if (const char *h = getenv("HOME")) if (*h) return h;
    if (passwd *pw = getpwuid(getuid())) return pw->pw_dir;
    return ".";
}
static std::string configDir()
{
    const char *x = getenv("XDG_CONFIG_HOME");
    return (x && *x) ? x : homeDir() + "/.config";
}
static std::string exePath() { char b[4096]; ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1); return n > 0 ? std::string(b, n) : "grouvi"; }
static void mkdirs(const std::string &p)
{
    for (size_t i = 1; i <= p.size(); ++i) if (i == p.size() || p[i] == '/') mkdir(p.substr(0, i).c_str(), 0755);
}
static void loadConfig()
{
    const std::string dir = configDir() + "/grouvi"; mkdirs(dir);
    g_cfgPath = dir + "/config.ini";
    std::string text;
    if (FILE *f = fopen(g_cfgPath.c_str(), "rb")) {
        char b[1024]; size_t n;
        while ((n = fread(b, 1, sizeof b, f)) > 0 && text.size() < 65536) text.append(b, n);
        fclose(f);
    }
    g_cfg = Config::parse(text);
}
static void saveConfig()
{
    if (FILE *f = fopen(g_cfgPath.c_str(), "wb")) { const std::string s = g_cfg.serialize(); fwrite(s.data(), 1, s.size(), f); fclose(f); }
}
static void syncAutostart()
{
    const std::string dir = configDir() + "/autostart", file = dir + "/grouvi.desktop";
    if (g_cfg.autostart) {
        mkdirs(dir);
        if (FILE *f = fopen(file.c_str(), "wb")) {
            fprintf(f, "[Desktop Entry]\nType=Application\nName=Grouvi\nExec=\"%s\" --minimizado\nTerminal=false\n", exePath().c_str());
            fclose(f);
        }
    } else unlink(file.c_str());
}
static void notify(const std::string &text)     // notify-send, só com o app em segundo plano
{
    if (!g_cfg.notifications || (g_visible && g_focus)) return;
    if (fork() == 0) {
        execlp("notify-send", "notify-send", "-a", "GROUVI", "-t", "4000", "GROUVI", text.c_str(), (char *)nullptr);
        _exit(0);
    }
}
static std::string localAddresses()
{
    std::string out; ifaddrs *ifa = nullptr;
    if (getifaddrs(&ifa) == 0) {
        for (auto *a = ifa; a; a = a->ifa_next) {
            if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK)) continue;
            char ip[64] = {}; inet_ntop(AF_INET, &((sockaddr_in *)a->ifa_addr)->sin_addr, ip, sizeof ip);
            out += std::string(ip) + "   (" + a->ifa_name + ")\n";
        }
        freeifaddrs(ifa);
    }
    return out.empty() ? "(nenhum adaptador de rede ativo encontrado)\n" : out;
}

// ---------------------------------------------------------------- teclas <-> códigos portáveis (mesmos valores "VK" do config)
static int vkFromKeysym(KeySym ks)
{
    if (ks >= XK_a && ks <= XK_z) return 'A' + int(ks - XK_a);
    if (ks >= XK_A && ks <= XK_Z) return 'A' + int(ks - XK_A);
    if (ks >= XK_0 && ks <= XK_9) return '0' + int(ks - XK_0);
    if (ks >= XK_F1 && ks <= XK_F24) return 0x70 + int(ks - XK_F1);
    if (ks == XK_Pause) return 0x13;
    if (ks == XK_Scroll_Lock) return 0x91;
    return 0;
}
static KeySym keysymFromVk(int vk)
{
    if (vk >= 'A' && vk <= 'Z') return XK_a + (vk - 'A');
    if (vk >= '0' && vk <= '9') return XK_0 + (vk - '0');
    if (vk >= 0x70 && vk <= 0x87) return XK_F1 + (vk - 0x70);
    if (vk == 0x13) return XK_Pause;
    if (vk == 0x91) return XK_Scroll_Lock;
    return NoSymbol;
}
static std::string keyName(const Key &k)
{
    if (k.empty()) return "(nenhum)";
    std::string s;
    if (k.mods & kModCtrl) s += "Ctrl+";
    if (k.mods & kModShift) s += "Shift+";
    if (k.mods & kModAlt) s += "Alt+";
    if (k.vk >= 0x70 && k.vk <= 0x87) s += "F" + std::to_string(k.vk - 0x6F);
    else if (k.vk == 0x13) s += "Pause";
    else if (k.vk == 0x91) s += "ScrollLock";
    else s += char(k.vk);
    return s;
}
static unsigned xmods(const Key &k) { return (k.mods & kModShift ? ShiftMask : 0) | (k.mods & kModCtrl ? ControlMask : 0) | (k.mods & kModAlt ? Mod1Mask : 0); }

static bool g_grabErr = false;
static int xerr(Display *, XErrorEvent *e) { if (e->request_code == 33 /*X_GrabKey*/) g_grabErr = true; return 0; }
static const unsigned kLocks[4] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
static void ungrab(const Key &k)
{
    if (k.empty()) return;
    const KeyCode kc = XKeysymToKeycode(dpy, keysymFromVk(k.vk)); if (!kc) return;
    for (unsigned l : kLocks) XUngrabKey(dpy, kc, xmods(k) | l, root);
}
static bool grab(const Key &k)
{
    const KeyCode kc = XKeysymToKeycode(dpy, keysymFromVk(k.vk));
    if (!kc) return false;
    g_grabErr = false;
    for (unsigned l : kLocks) XGrabKey(dpy, kc, xmods(k) | l, root, False, GrabModeAsync, GrabModeAsync);
    XSync(dpy, False);
    if (g_grabErr) { ungrab(k); return false; }
    return true;
}
static void registerHotkeys()
{
    for (int a = 0; a < A_Count; ++a) {
        ungrab(g_cfg.keys[a]);
        g_hkOk[a] = g_cfg.keys[a].empty() || grab(g_cfg.keys[a]);
    }
}
static void ungrabAll() { for (int a = 0; a < A_Count; ++a) ungrab(g_cfg.keys[a]); }

// ---------------------------------------------------------------- janela: mostrar / ocultar
static void sendActive()
{
    XEvent e{}; e.xclient.type = ClientMessage; e.xclient.window = win; e.xclient.message_type = aActive;
    e.xclient.format = 32; e.xclient.data.l[0] = 2;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
}
static void hideWindow() { XIconifyWindow(dpy, win, scr); trimMemory(); }
static void showWindow() { XMapRaised(dpy, win); sendActive(); g_dirty = true; }

// ---------------------------------------------------------------- áudio: mudo / surdo
static void setMute(bool on) { g_muted = on; g_audio->setMuted(on); setText(ID_MUTE, on ? "Microfone mutado" : "Mutar microfone"); }
static void setDeaf(bool on) { g_deaf = on; g_audio->setDeafened(on); setText(ID_DEAF, on ? "Áudio desativado" : "Desativar áudio"); }

// ---------------------------------------------------------------- aplicar configuração (vale na hora)
static int64_t g_nextUi = 0, g_nextTrim = 0;
static void updateMeterVisibility()
{
    const bool show = g_cfg.showMeter();
    setHidden(ID_LEVEL, !show); setHidden(ID_LEVELLBL, !show);
}
static void applyAll()
{
    g_audio->setNoiseSuppression(g_cfg.noise);
    g_audio->setQuality(g_cfg.opusComplexity(), g_cfg.opusBitrate());
    g_session->setIdleMs(g_cfg.netIdleMs());
    g_nextUi = g_inRoom ? nowMs() + g_cfg.uiIntervalMs() : 0;
    g_nextTrim = g_cfg.trimMemory() ? nowMs() + 30000 : 0;
    updateMeterVisibility();
    syncAutostart();
    g_dirty = true;
}

// ---------------------------------------------------------------- páginas
static void syncSettingsUi();
static void setFocus(int id);
static void showPage(int p)
{
    g_page = p; setFocus(-1);
    if (p == 1) updateMeterVisibility();
    if (p == 2) syncSettingsUi();
    g_dirty = true;
}
static void openSettings() { if (g_page != 2) g_prevPage = g_page; showPage(2); }

static void refreshList(bool force = false)
{
    auto parts = g_session->participants();
    std::vector<std::string> texts; std::vector<int> ids;
    const uint8_t me = g_session->myId();
    for (auto &p : parts) {
        const bool speaking = (p.first == me) ? g_audio->localSpeaking() : g_audio->isSpeaking(p.first);
        std::string t = (speaking ? "●  " : "      ") + p.second;
        if (p.first == me) t += "   (você)";
        if (p.first == 0) t += "   [host]";
        texts.push_back(t); ids.push_back(p.first);
    }
    if (!force && texts == g_listText) return;
    int selId = (g_sel >= 0 && g_sel < int(g_listIds.size())) ? g_listIds[g_sel] : -1;
    g_listText = texts; g_listIds = ids; g_sel = -1;
    for (size_t i = 0; i < ids.size(); ++i) if (ids[i] == selId) g_sel = int(i);
    g_dirty = true;
}
static void checkPeopleChanges()
{
    std::map<int, std::string> now;
    for (auto &p : g_session->participants()) now[p.first] = p.second;
    if (g_haveBaseline) {
        const int me = g_session->myId();
        for (auto &kv : now) if (kv.first != me && !g_prevPeople.count(kv.first)) notify(kv.second + " entrou na sala");
        for (auto &kv : g_prevPeople) if (kv.first != me && !now.count(kv.first)) notify(kv.second + " saiu da sala");
    }
    g_prevPeople = now; g_haveBaseline = true;
}

static void enterRoom()
{
    const bool host = g_session->role() == Session::Host;
    g_inRoom = true;
    setText(ID_ROOMTITLE, "ROOM ID:  " + g_session->roomId());
    if (host)
        setText(ID_ROOMINFO, "Room ID: " + g_session->roomId() + "\nVocê é o host. Passe o Room ID e o IP (porta " + std::to_string(g_session->port()) +
                             ", TCP e UDP):\n" + localAddresses() + "Com Radmin VPN, use o IP que começa com 26.");
    else
        setText(ID_ROOMINFO, "Room ID: " + g_session->roomId() + "\nConectado à sala.");
    setHidden(ID_KICK, !host);
    setMute(false); setDeaf(false);
    setEnabled(ID_CREATE, true); setEnabled(ID_JOIN, true);
    setStatus("Conectado");
    g_haveBaseline = false; checkPeopleChanges();
    refreshList(true);
    g_meter = 0.f; g_listScroll = 0;
    if (g_page == 2) g_prevPage = 1; else showPage(1);
    applyAll();
}
static void showUpdate()     // chamado na thread da interface quando o atualizador achou/instalou uma versão
{
    const Updater::Info s = g_upd.status();
    std::string msg = s.message;
    if (s.outcome == UpdateResult::Available) msg += " Ative \"Atualizar automaticamente\" em Configurações para instalar.";
    setText(ID_M_UPDMSG, msg);
    if (!g_inRoom && g_page == 0) setStatus(msg);
    notify(s.outcome == UpdateResult::Installed ? "Atualização instalada: reinicie o Grouvi" : "Nova versão do Grouvi disponível");
}
static void backHome(const std::string &status)
{
    g_inRoom = false; g_haveBaseline = false; g_nextUi = 0;
    g_audio->stop();
    g_listText.clear(); g_listIds.clear(); g_sel = -1; g_menuOpen = false; g_volDrag = false; g_volConfirm = false; g_netSecs = -1;
    if (g_page == 2) g_prevPage = 0; else showPage(0);
    setEnabled(ID_CREATE, true); setEnabled(ID_JOIN, true);
    setStatus(status);
    trimMemory();
}
static void doLeave() { g_session->leave(); backHome("Desconectado"); }

static void onCreate()
{
    std::string err;
    if (!g_audio->start(&err)) { setStatus(err); return; }
    int port = atoi(getText(ID_CPORT).c_str()), mx = atoi(getText(ID_CMAX).c_str());
    if (port < 1024 || port > 65535) { g_audio->stop(); setStatus("Porta inválida (use 1024 a 65535)."); return; }
    if (mx < 2) mx = 2;
    if (mx > 32) mx = 32;
    std::string name = getText(ID_NAME); if (name.empty()) name = "Host";
    if (!g_session->createRoom(name, uint16_t(port), getText(ID_CPASS), mx, &err)) { g_audio->stop(); setStatus(err); return; }
    enterRoom();
}
static void onJoin()
{
    std::string addr = getText(ID_JADDR);
    while (!addr.empty() && addr.back() == ' ') addr.pop_back();
    while (!addr.empty() && addr.front() == ' ') addr.erase(addr.begin());
    uint16_t port = kDefaultPort;
    size_t c = addr.rfind(':');
    if (c != std::string::npos && c > 0) {
        int p = atoi(addr.c_str() + c + 1);
        if (p > 0 && p < 65536) { port = uint16_t(p); addr = addr.substr(0, c); }
    }
    if (addr.empty()) { setStatus("Informe o endereço (IP) do host."); return; }
    std::string room = getText(ID_JROOM);
    if (room.empty()) { setStatus("Informe o Room ID."); return; }
    std::string err;
    if (!g_audio->start(&err)) { setStatus(err); return; }
    setEnabled(ID_CREATE, false); setEnabled(ID_JOIN, false);
    setStatus("Conectando a " + addr + ":" + std::to_string(port) + " ...");
    std::string name = getText(ID_NAME); if (name.empty()) name = "Jogador";
    g_session->joinRoom(name, addr, port, room, getText(ID_JPASS));
}

static void doAction(int a)
{
    switch (a) {
    case A_Mute:   if (!g_inRoom) return; setMute(!g_muted); notify(g_muted ? "Microfone mutado" : "Microfone ativado"); break;
    case A_Deafen: if (!g_inRoom) return; setDeaf(!g_deaf); notify(g_deaf ? "Áudio desativado" : "Áudio ativado"); break;
    case A_Window: if (g_visible) hideWindow(); else showWindow(); break;
    case A_Noise:
        g_cfg.noise = !g_cfg.noise; saveConfig(); applyAll(); syncSettingsUi();
        notify(g_cfg.noise ? "Supressão de ruído ligada" : "Supressão de ruído desligada"); break;
    case A_Leave:  if (!g_inRoom) return; doLeave(); notify("Você saiu da sala"); break;
    }
}

// ---------------------------------------------------------------- configurações
static void setMsg(const std::string &s) { setText(ID_SET_MSG, s); }
static void setHotkeyCtl(int a) { setText(ID_HK_BASE + a, keyName(g_cfg.keys[a])); }
static void syncSettingsUi()
{
    for (int i = 0; i < 3; ++i) setChecked(ID_P_UL + i, i == g_cfg.profile);
    for (int i = 0; i < 3; ++i) setChecked(ID_T_BW + i, i == g_cfg.theme);
    const bool ul = g_cfg.profile == UltraLite;
    setChecked(ID_M_ANIM, g_cfg.animationsOn()); setChecked(ID_M_FX, g_cfg.effectsOn());
    setEnabled(ID_M_ANIM, !ul); setEnabled(ID_M_FX, !ul);
    setChecked(ID_M_AUTO, g_cfg.autostart); setChecked(ID_M_NOTIFY, g_cfg.notifications); setChecked(ID_M_NOISE, g_cfg.noise); setChecked(ID_M_UPD, g_cfg.autoUpdate);
    for (int a = 0; a < A_Count; ++a) setHotkeyCtl(a);
    char b[400];
    snprintf(b, sizeof b, "Neste perfil: a tela atualiza a cada %d ms; voz em %d kbps (complexidade %d); medidor do microfone %s; %s",
             g_cfg.uiIntervalMs(), g_cfg.opusBitrate() / 1000, g_cfg.opusComplexity(), g_cfg.showMeter() ? "ligado" : "oculto",
             g_cfg.trimMemory() ? "memória liberada a cada 30 s." : "sem limpeza periódica de memória.");
    setText(ID_P_SUMMARY, b);
    const bool first = !g_cfg.setupDone;
    setText(ID_SET_TITLE, first ? "Configuração inicial" : "Configurações");
    setText(ID_SET_SUB, first ? "Escolha como o Grouvi vai funcionar. Tudo pode ser mudado depois em Configurações."
                              : "As mudanças valem na hora e ficam salvas neste computador.");
    setText(ID_SET_DONE, first ? "Começar" : "Voltar");
    std::string bad;
    for (int a = 0; a < A_Count; ++a) if (!g_cfg.keys[a].empty() && !g_hkOk[a]) bad += std::string(bad.empty() ? "" : "; ") + actionName(a);
    setMsg(bad.empty() ? "" : "Atalho(s) indisponível(is), em uso por outro programa: " + bad);
}
static void onProfile(int p) { g_cfg.applyProfileDefaults(p); saveConfig(); applyAll(); syncSettingsUi(); refreshList(true); }
static void onTheme(int t) { g_cfg.theme = t; saveConfig(); syncSettingsUi(); g_dirty = true; }
static void onModule(int id)
{
    const bool on = isChecked(id);
    switch (id) {
    case ID_M_ANIM:   g_cfg.animations = on; break;
    case ID_M_FX:     g_cfg.effects = on; break;
    case ID_M_AUTO:   g_cfg.autostart = on; break;
    case ID_M_NOTIFY: g_cfg.notifications = on; break;
    case ID_M_NOISE:  g_cfg.noise = on; break;
    case ID_M_UPD:    g_cfg.autoUpdate = on; g_upd.start(on); break;
    }
    saveConfig(); applyAll(); g_meterBand = -1;
}
static void onHotkeyPressed(int a, const Key &k)
{
    if (k == g_cfg.keys[a]) return;
    if (!keyAllowed(k)) { setMsg("Use duas teclas de modificação (ex.: Ctrl+Shift+M) ou uma tecla F1–F24, para não atrapalhar a digitação."); return; }
    const int cf = findConflict(g_cfg, a, k);
    if (cf >= 0) { setMsg(std::string("Essa combinação já é usada em: ") + actionName(cf)); return; }
    if (!grab(k)) { setMsg("Essa combinação está em uso por outro programa ou é reservada pelo sistema."); return; }
    ungrab(k);                                    // o teste passou; o atalho real é registrado ao sair do campo
    g_cfg.keys[a] = k; g_hkOk[a] = true; saveConfig();
    setHotkeyCtl(a); setMsg("Atalho salvo.");
}
static void onHotkeyClear(int a) { g_cfg.keys[a] = Key{}; g_hkOk[a] = true; saveConfig(); registerHotkeys(); setHotkeyCtl(a); setMsg("Atalho removido."); }
static void onHotkeyReset()
{
    Config d = Config::defaults();
    for (int a = 0; a < A_Count; ++a) { ungrab(g_cfg.keys[a]); g_cfg.keys[a] = d.keys[a]; }
    saveConfig(); registerHotkeys(); syncSettingsUi();
}
static void onSettingsDone()
{
    if (!g_cfg.setupDone) { g_cfg.setupDone = true; saveConfig(); }
    showPage(g_prevPage == 2 ? 0 : g_prevPage);
}

static void setFocus(int id)
{
    Wd *o = W(g_focusId), *n = W(id);
    const bool wasHk = o && o->k == K_HOTKEY, isHk = n && n->k == K_HOTKEY;
    g_focusId = id; g_dirty = true;
    if (!wasHk && isHk) ungrabAll();                 // enquanto captura uma combinação, os atalhos globais ficam soltos
    if (wasHk && !isHk) { registerHotkeys(); if (g_page == 2) syncSettingsUi(); }
}

// ---------------------------------------------------------------- construção da interface
static void buildUi()
{
    const int Y0 = 114;
    // ---- tela inicial (página 0) ----
    mk(K_LABEL, 0, 70, 8, 300, 36, "GROUVI", 0, 1);
    mk(K_LABEL, 0, 72, 44, 300, 16, "JUST VOICE. NOTHING ELSE.");
    mk(K_LABEL, 0, 16, 72, 90, 18, "Seu nome:");
    std::string user = "Jogador";
    if (const char *u = getenv("USER")) if (*u) user = u;
    mk(K_EDIT, 0, 110, 69, 316, 22, user, ID_NAME).maxlen = 32;
    mk(K_GROUP, 0, 10, 100, 424, 130, " Create Room ");
    mk(K_LABEL, 0, 24, 124, 130, 18, "Porta (TCP + UDP):");
    { Wd &e = mk(K_EDIT, 0, 160, 121, 70, 22, "45000", ID_CPORT); e.num = true; e.maxlen = 5; }
    mk(K_LABEL, 0, 250, 124, 124, 18, "Máx. participantes:");
    { Wd &e = mk(K_EDIT, 0, 376, 121, 44, 22, "8", ID_CMAX); e.num = true; e.maxlen = 2; }
    mk(K_LABEL, 0, 24, 154, 130, 18, "Senha (opcional):");
    { Wd &e = mk(K_EDIT, 0, 160, 151, 260, 22, "", ID_CPASS); e.pass = true; e.maxlen = 64; }
    mk(K_BUTTON, 0, 24, 188, 396, 28, "Create Room", ID_CREATE);
    mk(K_GROUP, 0, 10, 238, 424, 160, " Join Room ");
    mk(K_LABEL, 0, 24, 262, 176, 18, "IP do host (ip ou ip:porta):");
    mk(K_EDIT, 0, 200, 259, 220, 22, "", ID_JADDR).maxlen = 64;
    mk(K_LABEL, 0, 24, 292, 170, 18, "Room ID:");
    { Wd &e = mk(K_EDIT, 0, 200, 289, 220, 22, "", ID_JROOM); e.upper = true; e.maxlen = 16; }
    mk(K_LABEL, 0, 24, 322, 170, 18, "Senha (se tiver):");
    { Wd &e = mk(K_EDIT, 0, 200, 319, 220, 22, "", ID_JPASS); e.pass = true; e.maxlen = 64; }
    mk(K_BUTTON, 0, 24, 354, 396, 28, "Join Room", ID_JOIN);
    mk(K_LABEL, 0, 14, 410, 306, 60, "Desconectado", ID_STATUS);
    mk(K_BUTTON, 0, 330, 424, 104, 28, "Configurações", ID_OPEN_SET);

    // ---- sala (página 1) ----
    mk(K_LABEL, 1, 16, 12, 306, 26, "", ID_ROOMTITLE, 2);
    mk(K_BUTTON, 1, 330, 12, 96, 26, "Configurações", ID_ROOM_SET);
    mk(K_INFO, 1, 16, 46, 410, 92, "", ID_ROOMINFO);
    mk(K_LABEL, 1, 16, 146, 200, 16, "Participantes:");
    mk(K_BUTTON, 1, 330, 142, 96, 20, "Copiar ID", ID_COPY);
    mk(K_LIST, 1, 16, 164, 410, 170, "", ID_LIST);
    mk(K_LABEL, 1, 16, 344, 200, 16, "Entrada do microfone:", ID_LEVELLBL);
    mk(K_PROGRESS, 1, 16, 362, 410, 12, "", ID_LEVEL);
    mk(K_BUTTON, 1, 16, 388, 200, 30, "Mutar microfone", ID_MUTE);
    mk(K_BUTTON, 1, 226, 388, 200, 30, "Desativar áudio", ID_DEAF);
    mk(K_BUTTON, 1, 16, 430, 200, 30, "Remover selecionado", ID_KICK);
    mk(K_BUTTON, 1, 226, 430, 200, 30, "Desconectar", ID_LEAVE);

    // ---- configurações: comum (página 2) ----
    mk(K_LABEL, 2, 16, 6, 410, 32, "", ID_SET_TITLE, 1);
    mk(K_LABEL, 2, 18, 42, 410, 30, "", ID_SET_SUB);
    mk(K_BUTTON, 2, 10, 76, 104, 26, "Desempenho", ID_TAB0);
    mk(K_BUTTON, 2, 116, 76, 104, 26, "Módulos", ID_TAB1);
    mk(K_BUTTON, 2, 222, 76, 104, 26, "Atalhos", ID_TAB2);
    mk(K_BUTTON, 2, 328, 76, 104, 26, "Aparência", ID_TAB3);
    mk(K_BUTTON, 2, 324, 436, 110, 30, "Voltar", ID_SET_DONE);

    // ---- aba Desempenho (10) ----
    mk(K_LABEL, 10, 16, Y0, 410, 18, "Perfil de desempenho (controla recursos reais do app):");
    mk(K_RADIO, 10, 24, Y0 + 26, 300, 20, "Ultra Lite", ID_P_UL);
    mk(K_LABEL, 10, 44, Y0 + 46, 384, 34, "Mínimo de RAM e CPU: sem animações, efeitos nem medidor do microfone; voz em 24 kbps; libera memória a cada 30 s.");
    mk(K_RADIO, 10, 24, Y0 + 86, 300, 20, "Lite", ID_P_LITE);
    mk(K_LABEL, 10, 44, Y0 + 106, 384, 34, "Equilíbrio: animações leves, voz em 32 kbps e atualizações moderadas da tela.");
    mk(K_RADIO, 10, 24, Y0 + 146, 300, 20, "Normal", ID_P_NORMAL);
    mk(K_LABEL, 10, 44, Y0 + 166, 384, 34, "Visual completo (animações e efeitos), tela atualizada mais rápido e melhor qualidade de codificação.");
    mk(K_LABEL, 10, 16, Y0 + 214, 410, 52, "", ID_P_SUMMARY);
    mk(K_LABEL, 10, 16, Y0 + 270, 410, 34, "Trocar de perfil ajusta o padrão de animações, efeitos e supressão de ruído (você pode mudar na aba Módulos).");

    // ---- aba Módulos (11) ----
    struct M { int id; const char *name, *desc; };
    const M mods[] = {
        {ID_M_ANIM, "Animações da interface", "Medidor do microfone suave."},
        {ID_M_FX, "Efeitos visuais", "Destaque colorido em quem está falando e medidor colorido."},
        {ID_M_AUTO, "Iniciar com o sistema", "Abre o Grouvi ao entrar na sessão, já minimizado."},
        {ID_M_NOTIFY, "Notificações", "Avisa quando alguém entra/sai e confirma seus atalhos, com o Grouvi em segundo plano (usa notify-send)."},
        {ID_M_NOISE, "Supressão de ruído do microfone", "Reduz ventilador, chiado e teclado em tempo real. Leve: cerca de 1% de um núcleo."},
        {ID_M_UPD, "Atualizar automaticamente", "Procura versão nova ao abrir e instala sozinho, mantendo suas configurações. A nova versão vale ao reabrir o Grouvi."},
    };
    for (int i = 0; i < 6; ++i) {
        const int y = Y0 + i * 52;
        mk(K_CHECK, 11, 24, y, 400, 20, mods[i].name, mods[i].id);
        mk(K_LABEL, 11, 44, y + 20, 384, 30, mods[i].desc, mods[i].id == ID_M_UPD ? ID_M_UPDMSG : 0);
    }

    // ---- aba Atalhos (12) ----
    mk(K_LABEL, 12, 16, Y0, 410, 34, "Clique no campo e aperte a combinação. Use 2 teclas de modificação (Ctrl, Shift, Alt) + uma tecla, ou F1–F24.");
    for (int a = 0; a < A_Count; ++a) {
        const int y = Y0 + 42 + a * 38;
        mk(K_LABEL, 12, 24, y + 4, 176, 32, actionName(a));
        mk(K_HOTKEY, 12, 204, y, 150, 24, "", ID_HK_BASE + a);
        mk(K_BUTTON, 12, 362, y, 64, 24, "Limpar", ID_HKCLR_BASE + a);
    }
    mk(K_BUTTON, 12, 24, Y0 + 42 + 5 * 38 + 4, 160, 26, "Restaurar padrões", ID_HK_RESET);
    mk(K_LABEL, 12, 16, Y0 + 42 + 5 * 38 + 38, 410, 44, "", ID_SET_MSG);

    // ---- aba Aparência (13) ----
    mk(K_LABEL, 13, 16, Y0, 410, 18, "Cores do Grouvi (a mudança vale na hora):");
    mk(K_RADIO, 13, 24, Y0 + 26, 300, 20, "Preto e branco", ID_T_BW);
    mk(K_LABEL, 13, 44, Y0 + 46, 384, 34, "Fundo preto, texto branco e botões com borda branca. Contraste máximo.");
    mk(K_RADIO, 13, 24, Y0 + 86, 300, 20, "Cinza, azul e vermelho", ID_T_GBR);
    mk(K_LABEL, 13, 44, Y0 + 106, 384, 34, "Fundo cinza-grafite, destaques em azul e alertas em vermelho.");
    mk(K_RADIO, 13, 24, Y0 + 146, 300, 20, "Mesclado", ID_T_MIX);
    mk(K_LABEL, 13, 44, Y0 + 166, 384, 34, "Mistura tudo: fundo preto com texto branco, botões cinza, destaque azul e alertas vermelhos.");
}

// ---------------------------------------------------------------- desenho
static const int ROW = 20;
static C volColor(const Palette &p, int pct)
{
    const vol::Zone z = vol::zoneOf(pct);
    return z == vol::Extreme ? p.danger : (z == vol::Elevated ? C{230, 168, 50} : p.accent);
}
static int volTrackX() { return g_menuX + 20; }
static int volTrackW() { return VP_W - 40; }
static int volTrackY() { return g_menuY + 70; }
static int volThumbX(int pct) { return volTrackX() + int(vol::posFromPct(pct) * float(volTrackW()) + 0.5f); }
static bool inRect(int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }
static void fillCircle(int cx, int cy, int r, C c) { XSetForeground(dpy, gc, pixel(c)); XFillArc(dpy, pix, gc, cx - r, cy - r, 2 * r, 2 * r, 0, 360 * 64); }
static void fillRound(int x, int y, int w, int h, C c)       // barra com pontas arredondadas
{
    if (w <= 0) return;
    fillR(x + h / 2, y, std::max(0, w - h), h, c); fillCircle(x + h / 2, y + h / 2, h / 2, c); fillCircle(x + w - h / 2, y + h / 2, h / 2, c);
}
static void drawMenu(const Palette &p)        // painel do controle de volume
{
    const int w = VP_W, h = g_volConfirm ? VP_CH : VP_H;
    fillR(g_menuX, g_menuY, w, h, p.panel); frameR(g_menuX, g_menuY, w, h, p.border);
    drawText(g_menuX + 14, g_menuY + 8, w - 100, 24, "Volume de " + g_menuName, 3, p.dim);
    const C zc = volColor(p, g_volPct);
    drawText(g_menuX + w - 90, g_menuY + 4, 78, 30, std::to_string(g_volPct) + "%", 2, zc, 1);
    // barra
    const int tx = volTrackX(), tw = volTrackW(), ty = volTrackY(), tx100 = volThumbX(vol::kDefault), thx = volThumbX(g_volPct);
    fillRound(tx, ty - 3, tw, 6, p.btn);
    fillRound(tx, ty - 3, std::max(6, thx - tx), 6, zc);
    fillR(tx100, ty - 9, 1, 18, p.dim);                                   // marca do 100 recomendado (centro da barra)
    fillCircle(thx, ty, 10, p.bg); fillCircle(thx, ty, 8, g_volDrag ? zc : p.text); fillCircle(thx, ty, 3, zc);
    drawText(tx - 4, ty + 14, 30, 16, "0", 0, p.dim);
    drawText(tx100 - 40, ty + 14, 80, 16, "100", 0, p.dim, 1);
    drawText(tx + tw - 36, ty + 14, 40, 16, "1000", 0, p.dim, 1);
    // faixa atual
    std::string zn = vol::zoneName(vol::zoneOf(g_volPct));
    if (g_volDrag && g_volPct >= vol::kExtremeFrom && !g_volWarn.accepted) zn += " - solte para confirmar";
    drawText(g_menuX + 14, g_menuY + 100, w - 130, 20, zn, 0, zc);
    drawText(g_menuX + w - 108, g_menuY + 100, 96, 20, "Restaurar 100", 0, p.accent, 1);
    if (g_volConfirm) {
        const int by = g_menuY + VP_H;
        fillR(g_menuX + 1, by - 2, w - 2, 1, p.border);
        const auto lines = wrapLines(vol::warningText(), w - 28, 0);
        const int lh = fonts[0]->ascent + fonts[0]->descent + 2;
        for (size_t i = 0; i < lines.size(); ++i) drawText(g_menuX + 14, by + 6 + int(i) * lh, w - 28, lh, lines[i], 0, p.danger, 0, false);
        const int bwid = 120, bh = 26, byb = g_menuY + VP_CH - bh - 10;
        fillR(g_menuX + 14, byb, bwid, bh, p.btn); frameR(g_menuX + 14, byb, bwid, bh, p.danger);
        drawText(g_menuX + 14, byb, bwid, bh, "Continuar", 3, p.text, 1);
        fillR(g_menuX + w - 14 - bwid, byb, bwid, bh, p.btn); frameR(g_menuX + w - 14 - bwid, byb, bwid, bh, p.border);
        drawText(g_menuX + w - 14 - bwid, byb, bwid, bh, "Cancelar", 3, p.text, 1);
    }
}
static void draw()
{
    const Palette p = pal();
    fillR(0, 0, WIN_W, WIN_H, p.bg);
    for (const Wd &w : g_w) {
        if (!visible(w)) continue;
        switch (w.k) {
        case K_LABEL: {
            XftFont *ft = F(w.font);
            if (w.font == 0) {
                auto lines = wrapLines(w.text, w.w, 0);
                const int lh = ft->ascent + ft->descent + 1;
                for (size_t i = 0; i < lines.size(); ++i) drawText(w.x, w.y + int(i) * lh, w.w, lh, lines[i], 0, p.text, 0, false);
            } else drawText(w.x, w.y, w.w, w.h, w.text, w.font, p.text, 0, true);
            break; }
        case K_GROUP:
            frameR(w.x, w.y + 8, w.w, w.h - 8, p.border);
            { const int tw = textW(w.text, 0); fillR(w.x + 8, w.y, tw + 2, 16, p.bg); drawText(w.x + 9, w.y, tw + 2, 16, w.text, 0, p.text); }
            break;
        case K_EDIT: case K_HOTKEY: {
            const bool foc = g_focusId == w.id;
            fillR(w.x, w.y, w.w, w.h, p.panel); frameR(w.x, w.y, w.w, w.h, foc ? p.accent : p.border);
            std::string shown = w.text;
            if (w.pass) { shown.clear(); for (unsigned char c : w.text) if ((c & 0xC0) != 0x80) shown += "•"; }
            int caretX = 0;
            if (w.k == K_EDIT) {
                size_t cur = w.cur; if (cur > w.text.size()) cur = w.text.size();
                std::string pre = w.text.substr(0, cur);
                if (w.pass) { std::string t; for (unsigned char c : pre) if ((c & 0xC0) != 0x80) t += "•"; pre = t; }
                caretX = textW(pre, 0);
                Wd &m = const_cast<Wd &>(w);
                if (caretX - m.scroll > w.w - 10) m.scroll = caretX - (w.w - 10);
                if (caretX < m.scroll) m.scroll = caretX;
            }
            drawText(w.x + 4, w.y + 1, w.w - 8, w.h - 2, shown, 0, w.k == K_HOTKEY && foc ? p.dim : p.text, 0, true, -(w.k == K_EDIT ? w.scroll : 0));
            if (foc && w.k == K_EDIT) fillR(w.x + 4 + caretX - w.scroll, w.y + 3, 1, w.h - 6, p.text);
            break; }
        case K_INFO: {
            fillR(w.x, w.y, w.w, w.h, p.panel); frameR(w.x, w.y, w.w, w.h, p.border);
            auto lines = wrapLines(w.text, w.w - 12, 0);
            const int lh = F(0)->ascent + F(0)->descent + 1;
            for (size_t i = 0; i < lines.size() && int(i + 1) * lh < w.h; ++i) drawText(w.x + 6, w.y + 4 + int(i) * lh, w.w - 12, lh, lines[i], 0, p.text, 0, false);
            break; }
        case K_BUTTON: {
            const int id = w.id;
            const bool pressed = g_pressId == id, dis = !w.enabled;
            const bool isTab = id >= ID_TAB0 && id <= ID_TAB3, isState = id == ID_MUTE || id == ID_DEAF;
            const bool toggled = (isTab && id - ID_TAB0 == g_curTab) || (id == ID_MUTE && g_muted) || (id == ID_DEAF && g_deaf);
            const bool danger = id == ID_LEAVE || id == ID_KICK;
            C bg = p.btn, fg = p.text, bd = p.border;
            if (id == ID_CREATE || id == ID_JOIN || id == ID_SET_DONE) bd = p.accent;
            if (danger) { bd = p.danger; if (g_cfg.theme != 0) fg = p.danger; }
            if (toggled) {
                if (isState && g_cfg.theme != 0) { bg = p.danger; fg = {255, 255, 255}; bd = p.danger; }
                else { bg = p.sel; fg = p.selText; bd = p.sel; }
            }
            if (pressed) bg = toggled ? lighten(bg, 20) : lighten(p.btn, 28);
            if (dis) fg = p.dim;
            fillR(w.x, w.y, w.w, w.h, bg); frameR(w.x, w.y, w.w, w.h, bd);
            drawText(w.x, w.y, w.w, w.h, w.text, 0, fg, 1, true, pressed ? 1 : 0);
            if (g_focusId == id) { XSetForeground(dpy, gc, pixel(fg)); XDrawRectangle(dpy, pix, gc, w.x + 3, w.y + 3, w.w - 7, w.h - 7); }
            break; }
        case K_CHECK: case K_RADIO: {
            const C fg = w.enabled ? p.text : p.dim;
            const int by = w.y + (w.h - 14) / 2;
            fillR(w.x, by, 14, 14, p.panel);
            if (w.k == K_CHECK) {
                frameR(w.x, by, 14, 14, p.border);
                if (w.checked) fillR(w.x + 3, by + 3, 8, 8, w.enabled ? p.accent : p.dim);
            } else {
                fillR(w.x, by, 14, 14, p.bg);
                XSetForeground(dpy, gc, pixel(p.border)); XDrawArc(dpy, pix, gc, w.x, by, 13, 13, 0, 360 * 64);
                if (w.checked) { XSetForeground(dpy, gc, pixel(p.accent)); XFillArc(dpy, pix, gc, w.x + 3, by + 3, 8, 8, 0, 360 * 64); }
            }
            drawText(w.x + 22, w.y, w.w - 22, w.h, w.text, 0, fg);
            break; }
        case K_PROGRESS:
            fillR(w.x, w.y, w.w, w.h, p.panel);
            fillR(w.x, w.y, w.w * w.value / 100, w.h, (g_cfg.effectsOn() && g_meterBand == 2) ? p.danger : p.accent);
            break;
        case K_LIST: {
            fillR(w.x, w.y, w.w, w.h, p.panel); frameR(w.x, w.y, w.w, w.h, p.border);
            const bool fx = g_cfg.effectsOn();
            const int rows = (w.h - 2) / ROW;
            for (int i = 0; i < rows && i + g_listScroll < int(g_listText.size()); ++i) {
                const int idx = i + g_listScroll, y = w.y + 1 + i * ROW;
                const bool sel = idx == g_sel, speak = g_listText[idx].compare(0, 3, "●") == 0;
                if (sel) fillR(w.x + 1, y, w.w - 2, ROW, p.sel);
                drawText(w.x + 7, y, w.w - 10, ROW, g_listText[idx], (speak && fx) ? 3 : 0, sel ? p.selText : (speak && fx ? p.speak : p.text));
            }
            break; }
        }
    }
    if (g_page == 1 && g_netSecs >= 0) {                    // faixa de conexão perdida (contagem regressiva)
        fillR(16, 164, 410, 46, p.danger);
        drawText(26, 168, 390, 20, "Conexão perdida. Aguardando sua internet retornar... " + std::to_string(g_netSecs) + "s", 0, {255, 255, 255});
        drawText(26, 188, 390, 18, "Você continua na sala. Sem reconexão no prazo, será desconectado.", 0, {235, 235, 235});
    }
    if (g_menuOpen) drawMenu(p);
    XCopyArea(dpy, pix, win, gc, 0, 0, WIN_W, WIN_H, 0, 0);
    XFlush(dpy);
    g_dirty = false;
}

// ---------------------------------------------------------------- entrada
static size_t prevChar(const std::string &s, size_t i) { if (i == 0) return 0; --i; while (i > 0 && (s[i] & 0xC0) == 0x80) --i; return i; }
static size_t nextChar(const std::string &s, size_t i) { if (i >= s.size()) return s.size(); ++i; while (i < s.size() && (s[i] & 0xC0) == 0x80) ++i; return i; }
static size_t charCount(const std::string &s) { size_t n = 0; for (unsigned char c : s) if ((c & 0xC0) != 0x80) ++n; return n; }

static void insertText(Wd &e, const std::string &in)
{
    std::string add;
    for (unsigned char c : in) {
        if (c < 32 || c == 127) continue;
        if (e.num && !(c >= '0' && c <= '9')) continue;
        add += (e.upper && c >= 'a' && c <= 'z') ? char(c - 32) : char(c);
    }
    if (add.empty()) return;
    if (e.maxlen && charCount(e.text) + charCount(add) > size_t(e.maxlen)) return;
    if (e.cur > e.text.size()) e.cur = e.text.size();
    e.text.insert(e.cur, add); e.cur += add.size(); g_dirty = true;
}
static void clickWidget(int id)
{
    if (id >= ID_HKCLR_BASE && id < ID_HKCLR_BASE + A_Count) { onHotkeyClear(id - ID_HKCLR_BASE); return; }
    switch (id) {
    case ID_CREATE: onCreate(); break;
    case ID_JOIN: onJoin(); break;
    case ID_OPEN_SET: case ID_ROOM_SET: openSettings(); break;
    case ID_LEAVE: doLeave(); break;
    case ID_MUTE: setMute(!g_muted); break;
    case ID_DEAF: setDeaf(!g_deaf); break;
    case ID_COPY:
        g_clipOut = g_session->roomId();
        XSetSelectionOwner(dpy, aClip, win, CurrentTime);
        setText(ID_ROOMINFO, getText(ID_ROOMINFO)); notify("Room ID copiado");
        break;
    case ID_KICK:
        if (g_sel >= 0 && g_sel < int(g_listIds.size()) && g_listIds[g_sel] != 0) g_session->kick(uint8_t(g_listIds[g_sel]));
        break;
    case ID_TAB0: case ID_TAB1: case ID_TAB2: case ID_TAB3: g_curTab = id - ID_TAB0; showPage(2); break;
    case ID_T_BW: case ID_T_GBR: case ID_T_MIX: onTheme(id - ID_T_BW); break;
    case ID_P_UL: case ID_P_LITE: case ID_P_NORMAL: onProfile(id - ID_P_UL); break;
    case ID_HK_RESET: onHotkeyReset(); break;
    case ID_SET_DONE: onSettingsDone(); break;
    }
}
static Wd *hit(int x, int y)
{
    for (auto it = g_w.rbegin(); it != g_w.rend(); ++it) {
        Wd &w = *it;
        if (!visible(w) || w.k == K_LABEL || w.k == K_GROUP || w.k == K_PROGRESS || w.k == K_INFO) continue;
        if (x >= w.x && x < w.x + w.w && y >= w.y && y < w.y + w.h) return &w;
    }
    return nullptr;
}
static void openVolumeMenu(int x, int y)
{
    Wd *lb = W(ID_LIST);
    const int idx = (y - lb->y - 1) / ROW + g_listScroll;
    if (y < lb->y + 1 || idx < 0 || idx >= int(g_listIds.size())) return;
    const int id = g_listIds[idx];
    if (id == g_session->myId()) return;
    g_sel = idx; g_volTarget = id;
    std::string name = g_listText[idx];
    size_t p = 0; while (p < name.size() && (name.compare(p, 3, "●") == 0 || name[p] == ' ')) p += (name[p] == ' ') ? 1 : 3;
    name = name.substr(p);
    size_t e = name.find("   ("); if (e == std::string::npos) e = name.find("   ["); if (e != std::string::npos) name = name.substr(0, e);
    g_menuName = name;
    g_menuX = x; g_menuY = y;
    if (g_menuX + VP_W > WIN_W) g_menuX = WIN_W - VP_W;
    if (g_menuY + VP_CH > WIN_H) g_menuY = WIN_H - VP_CH;
    g_volPct = g_volPrev = vol::pctOfGain(g_audio->sourceGain(uint8_t(id)));
    g_volDrag = false; g_volConfirm = false;
    g_menuOpen = true; g_dirty = true;
}
static bool volTargetPresent() { for (int id : g_listIds) if (id == g_volTarget) return true; return false; }
static void volApply(int pct)       // o que se ouve: até 499 sempre; acima disso só depois de aceitar o aviso
{
    if (g_volTarget >= 0 && volTargetPresent()) g_audio->setSourceGain(uint8_t(g_volTarget), vol::gainOf(g_volWarn.applied(pct)));
}
static void volSet(int pct) { g_volPct = vol::clampPct(pct); volApply(g_volPct); g_dirty = true; }
static void volClose()
{
    if (g_volConfirm || g_volPct != g_volPrev) { if (g_volWarn.needsConfirm(g_volPct)) { g_volPct = g_volPrev; volApply(g_volPct); } }
    g_menuOpen = false; g_volDrag = false; g_volConfirm = false; g_dirty = true;
}
static void volCommit()             // depois de soltar a barra / mexer no teclado: pergunta só se precisar
{
    if (g_volWarn.needsConfirm(g_volPct)) g_volConfirm = true; else { g_volPrev = g_volPct; volApply(g_volPct); }
    g_dirty = true;
}
static void volAnswer(bool yes)
{
    if (yes) { g_volWarn.accepted = true; g_volPrev = g_volPct; volApply(g_volPct); }
    else { g_volPct = g_volPrev; volApply(g_volPct); }
    g_volConfirm = false; g_dirty = true;
}
static int volFromX(int x)
{
    float t = float(x - volTrackX()) / float(volTrackW()); t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
    return vol::snapToDefault(vol::pctFromPos(t));
}
static void onButtonPress(XButtonEvent &b)
{
    if (g_menuOpen) {
        const int ph = g_volConfirm ? VP_CH : VP_H;
        if (b.button != 1 || !inRect(b.x, b.y, g_menuX, g_menuY, VP_W, ph)) { volClose(); return; }   // clique fora: fecha
        if (g_volConfirm) {
            const int bwid = 120, bh = 26, byb = g_menuY + VP_CH - bh - 10;
            if (inRect(b.x, b.y, g_menuX + 14, byb, bwid, bh)) volAnswer(true);
            else if (inRect(b.x, b.y, g_menuX + VP_W - 14 - bwid, byb, bwid, bh)) volAnswer(false);
            return;
        }
        if (inRect(b.x, b.y, g_menuX + VP_W - 108, g_menuY + 100, 96, 20)) { volSet(vol::kDefault); volCommit(); return; }   // restaurar 100
        if (inRect(b.x, b.y, g_menuX, volTrackY() - 16, VP_W, 32)) { g_volDrag = true; volSet(volFromX(b.x)); }
        return;
    }
    Wd *w = hit(b.x, b.y);
    if (b.button == 4 || b.button == 5) {
        if (w && w->k == K_LIST) {
            const int rows = (w->h - 2) / ROW, maxs = std::max(0, int(g_listText.size()) - rows);
            g_listScroll = std::min(maxs, std::max(0, g_listScroll + (b.button == 4 ? -1 : 1))); g_dirty = true;
        }
        return;
    }
    if (!w) { setFocus(-1); return; }
    if (b.button == 3) { if (w->k == K_LIST && g_session->role() != Session::None) openVolumeMenu(b.x, b.y); return; }
    if (b.button != 1) return;
    switch (w->k) {
    case K_EDIT: {
        setFocus(w->id);
        size_t best = 0; int bestd = 1 << 30;
        for (size_t i = 0; i <= w->text.size(); i = nextChar(w->text, i)) {
            std::string pre = w->text.substr(0, i);
            if (w->pass) { std::string t; for (unsigned char c : pre) if ((c & 0xC0) != 0x80) t += "•"; pre = t; }
            const int d = std::abs(w->x + 4 + textW(pre, 0) - w->scroll - b.x);
            if (d < bestd) { bestd = d; best = i; }
            if (i == w->text.size()) break;
        }
        w->cur = best; break; }
    case K_HOTKEY: setFocus(w->id); break;
    case K_BUTTON: if (w->enabled) { g_pressId = w->id; setFocus(-1); g_dirty = true; } break;
    case K_CHECK: if (w->enabled) { setFocus(-1); w->checked = !w->checked; onModule(w->id); } break;
    case K_RADIO: if (w->enabled) { setFocus(-1); clickWidget(w->id); } break;
    case K_LIST: { setFocus(-1); const int idx = (b.y - w->y - 1) / ROW + g_listScroll; g_sel = (idx >= 0 && idx < int(g_listIds.size())) ? idx : -1; g_dirty = true; break; }
    default: break;
    }
}
static void onButtonRelease(XButtonEvent &b)
{
    if (g_volDrag && b.button == 1) { g_volDrag = false; volCommit(); return; }
    if (g_pressId < 0) return;
    const int id = g_pressId; g_pressId = -1; g_dirty = true;
    Wd *w = hit(b.x, b.y);
    if (w && w->id == id && b.button == 1) clickWidget(id);
}
static void editIds(std::vector<int> &out) { for (auto &w : g_w) if (visible(w) && (w.k == K_EDIT)) out.push_back(w.id); }

static void onKey(XKeyEvent &k)
{
    char buf[64]; KeySym ks = NoSymbol; int n = 0;
    if (xic) { Status st; n = Xutf8LookupString(xic, &k, buf, sizeof buf - 1, &ks, &st); if (st != XLookupChars && st != XLookupBoth && st != XLookupKeySym) n = 0; }
    else n = XLookupString(&k, buf, sizeof buf - 1, &ks, nullptr);
    if (ks == NoSymbol) ks = XLookupKeysym(&k, 0);
    buf[n > 0 ? n : 0] = 0;
    if (g_menuOpen) {
        if (g_volConfirm) { if (ks == XK_Return || ks == XK_KP_Enter) volAnswer(true); else if (ks == XK_Escape) volAnswer(false); return; }
        int d = 0;
        if (ks == XK_Escape || ks == XK_Return || ks == XK_KP_Enter) { volClose(); return; }
        else if (ks == XK_Left) d = -1; else if (ks == XK_Right) d = 1;
        else if (ks == XK_Down) d = -10; else if (ks == XK_Up) d = 10;
        else if (ks == XK_Page_Down) d = -50; else if (ks == XK_Page_Up) d = 50;
        else if (ks == XK_Home) { volSet(0); volCommit(); return; }
        if (d) { volSet(g_volPct + d); volCommit(); }
        return;
    }

    Wd *f = W(g_focusId);
    if (f && f->k == K_HOTKEY) {                         // captura de atalho
        const int a = f->id - ID_HK_BASE;
        const KeySym base = XLookupKeysym(&k, 0);
        const int vk = vkFromKeysym(base);
        if (ks == XK_Escape) { setFocus(-1); return; }
        if (vk == 0) { if (!(ks >= XK_Shift_L && ks <= XK_Hyper_R)) setMsg("Tecla não suportada: use letras, números, F1–F24, Pause ou ScrollLock."); return; }
        Key key; key.vk = uint8_t(vk);
        key.mods = uint8_t((k.state & ShiftMask ? kModShift : 0) | (k.state & ControlMask ? kModCtrl : 0) | (k.state & Mod1Mask ? kModAlt : 0));
        onHotkeyPressed(a, key);
        return;
    }
    std::vector<int> eds; editIds(eds);
    if (ks == XK_Tab || ks == XK_ISO_Left_Tab) {
        if (eds.empty()) return;
        size_t i = 0; for (; i < eds.size(); ++i) if (eds[i] == g_focusId) break;
        const bool back = ks == XK_ISO_Left_Tab || (k.state & ShiftMask);
        i = (i >= eds.size()) ? 0 : (back ? (i + eds.size() - 1) % eds.size() : (i + 1) % eds.size());
        setFocus(eds[i]); if (Wd *e = W(eds[i])) e->cur = e->text.size();
        return;
    }
    if (!f) return;
    if (f->k == K_EDIT) {
        const bool ctrl = k.state & ControlMask;
        if ((ctrl && (ks == XK_v || ks == XK_V)) || (ks == XK_Insert && (k.state & ShiftMask))) {
            XConvertSelection(dpy, aClip, aUtf8, aProp, win, CurrentTime); return;
        }
        if (ks == XK_Return || ks == XK_KP_Enter) { if (f->id >= ID_JADDR && f->id <= ID_JPASS) onJoin(); else onCreate(); return; }
        if (ks == XK_BackSpace) { size_t p = prevChar(f->text, f->cur); f->text.erase(p, f->cur - p); f->cur = p; }
        else if (ks == XK_Delete) { size_t e = nextChar(f->text, f->cur); f->text.erase(f->cur, e - f->cur); }
        else if (ks == XK_Left) f->cur = prevChar(f->text, f->cur);
        else if (ks == XK_Right) f->cur = nextChar(f->text, f->cur);
        else if (ks == XK_Home) f->cur = 0;
        else if (ks == XK_End) f->cur = f->text.size();
        else if (!ctrl && n > 0) insertText(*f, std::string(buf, n));
        g_dirty = true;
    }
}

// ---------------------------------------------------------------- eventos da sessão (thread de rede -> UI)
static std::mutex g_evMu; static std::vector<std::pair<int, std::string>> g_events;
static void drainEvents()
{
    char junk[64]; while (read(g_wake[0], junk, sizeof junk) > 0) {}
    std::vector<std::pair<int, std::string>> evs; { std::lock_guard<std::mutex> lk(g_evMu); evs.swap(g_events); }
    for (auto &e : evs) {
        switch (Session::EventType(e.first)) {
        case Session::EvJoined: enterRoom(); break;
        case Session::EvParticipants: if (g_session->role() != Session::None) { refreshList(true); checkPeopleChanges(); } break;
        case Session::EvConnectionLost: g_netSecs = atoi(e.second.c_str()); g_dirty = true; notify("Conexão perdida. Aguardando sua internet retornar..."); break;
        case Session::EvReconnecting: g_netSecs = atoi(e.second.c_str()); g_dirty = true; break;
        case Session::EvReconnected: g_netSecs = -1; g_dirty = true; notify("Conexão restabelecida"); if (g_session->role() != Session::None) refreshList(true); break;
        case Session::EvDisconnected: if (g_inRoom) notify("Desconectado: " + e.second); backHome(e.second); break;
        }
    }
}
static void uiTick()
{
    if (g_page != 1 || !g_visible) return;
    if (g_cfg.showMeter()) {
        const float lv = g_audio->inputLevel();
        const float step = 0.07f * float(g_cfg.uiIntervalMs()) / 100.f;
        const float old = g_meter;
        if (g_cfg.animationsOn()) g_meter = lv > g_meter ? lv : (g_meter - step > 0.f ? g_meter - step : 0.f); else g_meter = lv;
        Wd *pb = W(ID_LEVEL);
        const int v = int(g_meter * 100);
        const int band = (g_cfg.effectsOn() && g_meter > 0.85f) ? 2 : 0;
        if (pb && (pb->value != v || band != g_meterBand)) { pb->value = v; g_meterBand = band; g_dirty = true; }
        (void)old;
    }
    refreshList(false);
}

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "");
    signal(SIGPIPE, SIG_IGN); signal(SIGCHLD, SIG_IGN);
    bool startMin = false;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--minimizado")) startMin = true;
        if (!strcmp(argv[i], "--version")) { printf("%s\n", GRV_VERSION); return 0; }   // usado pelo atualizador para testar o arquivo novo
    }

    if (!(dpy = XOpenDisplay(nullptr))) { fprintf(stderr, "Grouvi: não foi possível abrir o display X11 (DISPLAY).\n"); return 1; }
    XSetErrorHandler(xerr);
    scr = DefaultScreen(dpy); root = RootWindow(dpy, scr); vis = DefaultVisual(dpy, scr); cmap = DefaultColormap(dpy, scr); depth = DefaultDepth(dpy, scr);
    if (vis->c_class != TrueColor && vis->c_class != DirectColor) { fprintf(stderr, "Grouvi: requer display TrueColor.\n"); return 1; }

    netInit(); loadConfig();
    if (pipe(g_wake) != 0) return 1;
    fcntl(g_wake[0], F_SETFL, O_NONBLOCK); fcntl(g_wake[1], F_SETFL, O_NONBLOCK);
    plat::cleanupOld(plat::exePath());                         // restos da atualização anterior
    g_upd.setOnChange([] { char c = 1; if (write(g_wake[1], &c, 1) < 0) {} });
    g_upd.start(g_cfg.autoUpdate);                             // verifica ao iniciar e a cada 6 h (em segundo plano)

    AudioEngine audio; Session session(&audio);
    g_audio = &audio; g_session = &session;
    session.setEventHandler([](Session::EventType t, const std::string &s) {
        { std::lock_guard<std::mutex> lk(g_evMu); g_events.emplace_back(int(t), s); }
        char c = 1; if (write(g_wake[1], &c, 1) < 0) {}
    });

    fonts[0] = XftFontOpenName(dpy, scr, "sans:pixelsize=13");
    fonts[1] = XftFontOpenName(dpy, scr, "sans:bold:pixelsize=26");
    fonts[2] = XftFontOpenName(dpy, scr, "sans:bold:pixelsize=20");
    fontBold = XftFontOpenName(dpy, scr, "sans:bold:pixelsize=13");
    if (!fonts[0] || !fonts[1] || !fonts[2] || !fontBold) { fprintf(stderr, "Grouvi: nenhuma fonte encontrada (instale ttf-dejavu ou similar).\n"); return 1; }

    XSetWindowAttributes at{}; at.background_pixel = pixel(pal().bg);
    at.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | ButtonMotionMask | StructureNotifyMask | FocusChangeMask;
    win = XCreateWindow(dpy, root, 0, 0, WIN_W, WIN_H, 0, depth, InputOutput, vis, CWBackPixel | CWEventMask, &at);
    pix = XCreatePixmap(dpy, win, WIN_W, WIN_H, depth);
    gc = XCreateGC(dpy, win, 0, nullptr);
    xd = XftDrawCreate(dpy, pix, vis, cmap);

    aDelete = XInternAtom(dpy, "WM_DELETE_WINDOW", False); aUtf8 = XInternAtom(dpy, "UTF8_STRING", False);
    aClip = XInternAtom(dpy, "CLIPBOARD", False); aTargets = XInternAtom(dpy, "TARGETS", False); aProp = XInternAtom(dpy, "GRV_PASTE", False);
    aActive = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False); aWmName = XInternAtom(dpy, "_NET_WM_NAME", False); aIcon = XInternAtom(dpy, "_NET_WM_ICON", False);
    XSetWMProtocols(dpy, win, &aDelete, 1);
    const char *title = "GROUVI — JUST VOICE. NOTHING ELSE.";
    XStoreName(dpy, win, "GROUVI");
    XChangeProperty(dpy, win, aWmName, aUtf8, 8, PropModeReplace, (const unsigned char *)title, int(strlen(title)));
    XSizeHints sh{}; sh.flags = PMinSize | PMaxSize; sh.min_width = sh.max_width = WIN_W; sh.min_height = sh.max_height = WIN_H;
    XSetWMNormalHints(dpy, win, &sh);
    XClassHint ch{(char *)"grouvi", (char *)"Grouvi"}; XSetClassHint(dpy, win, &ch);
#ifdef GRV_HAVE_ICON
    #include "icon_data.h"
    XChangeProperty(dpy, win, aIcon, XA_CARDINAL, 32, PropModeReplace, (const unsigned char *)kIconData, int(sizeof kIconData / sizeof *kIconData));
#endif

    if (XSetLocaleModifiers("") && (xim = XOpenIM(dpy, nullptr, nullptr, nullptr)))
        xic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, win, XNFocusWindow, win, nullptr);

    const bool first = !g_cfg.setupDone;
    buildUi();
    registerHotkeys();
    showPage(0);
    if (first) openSettings();
    applyAll();
    const bool iconic = startMin && !first;
    XWMHints wh{}; wh.flags = StateHint; wh.initial_state = iconic ? IconicState : NormalState; XSetWMHints(dpy, win, &wh);
    g_visible = !iconic;
    XMapWindow(dpy, win);

    const int xfd = ConnectionNumber(dpy);
    while (!g_quit) {
        while (XPending(dpy)) {
            XEvent ev; XNextEvent(dpy, &ev);
            if (XFilterEvent(&ev, 0)) continue;
            switch (ev.type) {
            case Expose: g_dirty = true; break;
            case ButtonPress: onButtonPress(ev.xbutton); break;
            case ButtonRelease: onButtonRelease(ev.xbutton); break;
            case MotionNotify: if (g_volDrag) { while (XCheckTypedWindowEvent(dpy, win, MotionNotify, &ev)) {} volSet(volFromX(ev.xmotion.x)); } break;   // arrasto da barra (só o último movimento)
            case KeyPress:
                if (ev.xkey.window == root) {            // atalho global
                    const KeySym ks = XLookupKeysym(&ev.xkey, 0);
                    const int vk = vkFromKeysym(ks);
                    const unsigned m = ev.xkey.state & (ShiftMask | ControlMask | Mod1Mask);
                    for (int a = 0; a < A_Count; ++a) if (!g_cfg.keys[a].empty() && g_cfg.keys[a].vk == vk && xmods(g_cfg.keys[a]) == m) { doAction(a); break; }
                } else onKey(ev.xkey);
                break;
            case FocusIn: if (ev.xfocus.mode == NotifyNormal || ev.xfocus.mode == NotifyWhileGrabbed) { g_focus = true; if (xic) XSetICFocus(xic); } break;
            case FocusOut:
                if (ev.xfocus.mode == NotifyNormal) { g_focus = false; if (xic) XUnsetICFocus(xic); if (W(g_focusId) && W(g_focusId)->k == K_HOTKEY) setFocus(-1); }
                break;
            case MapNotify: g_visible = true; g_dirty = true; if (g_nextUi) g_nextUi = nowMs(); break;
            case UnmapNotify: g_visible = false; break;
            case SelectionNotify:
                if (ev.xselection.property == aProp) {
                    Atom type; int fmt; unsigned long nit, after; unsigned char *data = nullptr;
                    if (XGetWindowProperty(dpy, win, aProp, 0, 1024, True, AnyPropertyType, &type, &fmt, &nit, &after, &data) == Success && data) {
                        if (Wd *f = W(g_focusId)) if (f->k == K_EDIT) insertText(*f, std::string((char *)data, nit));
                        XFree(data);
                    }
                }
                break;
            case SelectionRequest: {
                XSelectionRequestEvent &r = ev.xselectionrequest;
                XSelectionEvent s{}; s.type = SelectionNotify; s.requestor = r.requestor; s.selection = r.selection; s.target = r.target; s.time = r.time; s.property = 0;
                if (r.target == aTargets) {
                    Atom t[3] = {aTargets, aUtf8, XA_STRING};
                    XChangeProperty(dpy, r.requestor, r.property, XA_ATOM, 32, PropModeReplace, (unsigned char *)t, 3); s.property = r.property;
                } else if (r.target == aUtf8 || r.target == XA_STRING) {
                    XChangeProperty(dpy, r.requestor, r.property, r.target, 8, PropModeReplace, (const unsigned char *)g_clipOut.data(), int(g_clipOut.size())); s.property = r.property;
                }
                XSendEvent(dpy, r.requestor, False, 0, (XEvent *)&s);
                break; }
            case ClientMessage: if (Atom(ev.xclient.data.l[0]) == aDelete) g_quit = true; break;
            }
        }
        drainEvents();
        if (g_upd.takeChanged()) showUpdate();
        const int64_t now = nowMs();
        if (g_nextUi && now >= g_nextUi) { uiTick(); g_nextUi = now + g_cfg.uiIntervalMs(); }
        if (g_nextTrim && now >= g_nextTrim) { trimMemory(); g_nextTrim = now + 30000; }
        if (g_dirty && g_visible) draw();

        int timeout = -1;
        auto upd = [&](int64_t t) { if (t) { int d = int(t - nowMs()); if (d < 0) d = 0; if (timeout < 0 || d < timeout) timeout = d; } };
        if (g_visible) upd(g_nextUi);
        upd(g_nextTrim);
        XFlush(dpy);
        pollfd pf[2] = {{xfd, POLLIN, 0}, {g_wake[0], POLLIN, 0}};
        poll(pf, 2, timeout);
    }
    session.leave(); audio.stop();
    ungrabAll();
    if (xic) XDestroyIC(xic);
    if (xim) XCloseIM(xim);
    XCloseDisplay(dpy);
    return 0;
}
