#pragma once
// GROUVI - Configurações (perfil, módulos e atalhos). Sem dependências: texto "chave=valor" salvo localmente.
// Cada opção aqui controla algo REAL no app (ver win_main.cpp / audio_engine.cpp / session.cpp).
#include <cstdint>
#include <cstdlib>
#include <string>

namespace grv {

enum Profile { UltraLite = 0, Lite = 1, Normal = 2 };
enum Action { A_Mute = 0, A_Deafen, A_Window, A_Noise, A_Leave, A_Count };

// Modificadores com os mesmos valores do RegisterHotKey do Windows (MOD_ALT=1, MOD_CONTROL=2, MOD_SHIFT=4).
constexpr uint8_t kModAlt = 1, kModCtrl = 2, kModShift = 4;

struct Key {
    uint8_t vk = 0, mods = 0;
    bool empty() const { return vk == 0; }
    bool operator==(const Key &o) const { return vk == o.vk && mods == o.mods; }
};

inline const char *actionName(int a)
{
    static const char *n[A_Count] = {"Mutar/desmutar microfone", "Ativar/desativar áudio", "Abrir/ocultar o Grouvi",
                                     "Ligar/desligar supressão de ruído", "Sair da sala"};
    return (a >= 0 && a < A_Count) ? n[a] : "";
}

struct Config {
    int  profile = Lite;
    int  theme = 1;                 // 0 = preto e branco, 1 = cinza/azul/vermelho, 2 = mesclado
    bool setupDone = false;
    bool animations = true, effects = false, autostart = false, tray = false, notifications = true, noise = false;
    bool autoUpdate = true;         // instala atualizações sozinho (desligado: só avisa que há versão nova)
    Key  keys[A_Count];

    // Padrões dos atalhos: Ctrl+Shift+letra (Ctrl+Alt colide com o AltGr de teclados ABNT2).
    void defaultKeys()
    {
        const uint8_t m = kModCtrl | kModShift;
        keys[A_Mute]   = {'M', m};
        keys[A_Deafen] = {'D', m};
        keys[A_Window] = {'G', m};
        keys[A_Noise]  = {'N', m};
        keys[A_Leave]  = {'Q', m};
    }
    // O perfil define o padrão de animações, efeitos e supressão de ruído.
    void applyProfileDefaults(int p)
    {
        profile = p < 0 ? 0 : (p > 2 ? 2 : p);
        animations = profile != UltraLite;
        effects    = profile == Normal;
        noise      = profile == Normal;
    }
    static Config defaults()
    {
        Config c; c.defaultKeys(); c.applyProfileDefaults(Lite); return c;
    }

    // ---- o que cada perfil controla de verdade ----
    int  uiIntervalMs() const   { return profile == UltraLite ? 250 : (profile == Lite ? 150 : 100); }   // atualização da tela
    int  opusComplexity() const { return profile == UltraLite ? 2 : (profile == Lite ? 4 : 5); }          // CPU do codificador
    int  opusBitrate() const    { return profile == UltraLite ? 24000 : 32000; }                          // bitrate da voz
    int  netIdleMs() const      { return profile == UltraLite ? 100 : 50; }                               // despertar da rede parada
    bool showMeter() const      { return profile != UltraLite; }                                          // medidor do microfone
    bool trimMemory() const     { return profile == UltraLite; }                                          // libera memória a cada 30 s
    bool animationsOn() const   { return animations && profile != UltraLite; }
    bool effectsOn() const      { return effects && profile != UltraLite; }

    std::string serialize() const
    {
        std::string s;
        auto b = [&](const char *k, bool v) { s += std::string(k) + "=" + (v ? "1" : "0") + "\n"; };
        s += "profile=" + std::to_string(profile) + "\n";
        s += "theme=" + std::to_string(theme) + "\n";
        b("setup_done", setupDone); b("animations", animations); b("effects", effects);
        b("autostart", autostart); b("tray", tray); b("notifications", notifications); b("noise", noise); b("auto_update", autoUpdate);
        static const char *kn[A_Count] = {"key_mute", "key_deafen", "key_window", "key_noise", "key_leave"};
        for (int i = 0; i < A_Count; ++i)
            s += std::string(kn[i]) + "=" + std::to_string(keys[i].vk) + "," + std::to_string(keys[i].mods) + "\n";
        return s;
    }

    static Config parse(const std::string &text)
    {
        Config c = defaults();
        static const char *kn[A_Count] = {"key_mute", "key_deafen", "key_window", "key_noise", "key_leave"};
        size_t pos = 0;
        while (pos < text.size()) {
            size_t e = text.find('\n', pos);
            if (e == std::string::npos) e = text.size();
            std::string line = text.substr(pos, e - pos);
            pos = e + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
            const bool on = (v == "1");
            if (k == "profile") { const int p = std::atoi(v.c_str()); c.profile = p < 0 ? 0 : (p > 2 ? 2 : p); }
            else if (k == "theme") { const int t = std::atoi(v.c_str()); c.theme = t < 0 ? 0 : (t > 2 ? 2 : t); }
            else if (k == "setup_done") c.setupDone = on;
            else if (k == "animations") c.animations = on;
            else if (k == "effects") c.effects = on;
            else if (k == "autostart") c.autostart = on;
            else if (k == "tray") c.tray = on;
            else if (k == "notifications") c.notifications = on;
            else if (k == "noise") c.noise = on;
            else if (k == "auto_update") c.autoUpdate = on;
            else for (int i = 0; i < A_Count; ++i) if (k == kn[i]) {
                const size_t cm = v.find(',');
                if (cm == std::string::npos) break;
                const int vk = std::atoi(v.substr(0, cm).c_str()), md = std::atoi(v.substr(cm + 1).c_str());
                if (vk >= 0 && vk <= 255 && md >= 0 && md <= 7) c.keys[i] = {uint8_t(vk), uint8_t(md)};
            }
        }
        // Defesa: dois atalhos iguais num arquivo editado à mão -> o segundo é limpo.
        for (int i = 0; i < A_Count; ++i)
            for (int j = 0; j < i; ++j)
                if (!c.keys[i].empty() && c.keys[i] == c.keys[j]) c.keys[i] = Key{};
        return c;
    }
};

// Regra de segurança dos atalhos GLOBAIS: não permitir teclas soltas ou combinações comuns (Ctrl+C, Shift+A...)
// que travariam a digitação ou o copiar/colar no PC inteiro. Vale: 2+ modificadores, ou F1-F24, Pause, ScrollLock.
inline bool keyAllowed(const Key &k)
{
    if (k.vk == 0) return false;
    const int mods = (k.mods & kModAlt ? 1 : 0) + (k.mods & kModCtrl ? 1 : 0) + (k.mods & kModShift ? 1 : 0);
    if (mods >= 2) return true;
    return (k.vk >= 0x70 && k.vk <= 0x87) || k.vk == 0x13 || k.vk == 0x91;
}

// Retorna a ação que já usa essa combinação (ou -1). 'self' é ignorado (a própria ação).
inline int findConflict(const Config &c, int self, const Key &k)
{
    if (k.empty()) return -1;
    for (int i = 0; i < A_Count; ++i) if (i != self && c.keys[i] == k) return i;
    return -1;
}

} // namespace grv
