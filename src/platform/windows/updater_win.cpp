// GROUVI (Windows) - parte do atualizador que depende do sistema: WinHTTP (TLS do Windows) e troca do .exe por renomeação.
// Um .exe em execução não pode ser sobrescrito, mas pode ser renomeado: Grouvi.exe -> Grouvi.exe.old, e o novo vira Grouvi.exe.
#include "updater_platform.h"
#include <windows.h>
#include <winhttp.h>
#include <vector>

#ifndef WINHTTP_OPTION_SECURE_PROTOCOLS
#define WINHTTP_OPTION_SECURE_PROTOCOLS 84
#endif

namespace grv { namespace plat {

static std::wstring toW(const std::string &s)
{
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
    return w;
}
static std::string toU8(const std::wstring &w)
{
    if (w.empty()) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

bool httpFetch(const std::string &url, const std::string &dest, uint64_t maxBytes, int timeoutSec, std::string &err)
{
    const std::wstring wurl = toW(url), wdest = toW(dest);
    URL_COMPONENTSW uc{}; uc.dwStructSize = sizeof uc;
    uc.dwSchemeLength = uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = DWORD(-1);
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) { err = "endereço inválido"; return false; }
    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength), path(uc.lpszUrlPath, uc.dwUrlPathLength + uc.dwExtraInfoLength);
    const bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;

    HINTERNET s = WinHttpOpen(L"Grouvi-Updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!s) { err = "WinHTTP indisponível"; return false; }
    DWORD tls = 0x800 | 0x2000;                                          // TLS 1.2 e 1.3 (o Windows 7 só entende 1.2)
    if (!WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof tls)) { tls = 0x800; WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls, sizeof tls); }
    const int ms = timeoutSec * 1000; WinHttpSetTimeouts(s, ms, ms, ms, ms);
    bool ok = false; HANDLE f = INVALID_HANDLE_VALUE;
    HINTERNET c = WinHttpConnect(s, host.c_str(), uc.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    if (!r) err = "falha de conexão";
    else if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(r, nullptr)) err = "sem resposta do servidor (erro " + std::to_string(GetLastError()) + ")";
    else {
        DWORD code = 0, sz = sizeof code;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
        if (code != 200) err = "servidor respondeu HTTP " + std::to_string(code);
        else if ((f = CreateFileW(wdest.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)) == INVALID_HANDLE_VALUE) err = "não foi possível gravar o arquivo";
        else {
            std::vector<char> buf(64 * 1024); uint64_t total = 0; ok = true;
            for (;;) {
                DWORD n = 0;
                if (!WinHttpReadData(r, buf.data(), DWORD(buf.size()), &n)) { err = "download interrompido"; ok = false; break; }
                if (n == 0) break;
                total += n; if (total > maxBytes) { err = "arquivo grande demais"; ok = false; break; }
                DWORD w = 0; if (!WriteFile(f, buf.data(), n, &w, nullptr) || w != n) { err = "erro ao gravar"; ok = false; break; }
            }
        }
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    if (!ok) DeleteFileW(wdest.c_str());
    return ok;
}

bool readFile(const std::string &path, std::string &out, size_t maxBytes)
{
    HANDLE f = CreateFileW(toW(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    out.clear(); std::vector<char> b(65536); DWORD n; bool ok = true;
    while (ReadFile(f, b.data(), DWORD(b.size()), &n, nullptr) && n > 0) { out.append(b.data(), n); if (out.size() > maxBytes) { ok = false; break; } }
    CloseHandle(f); return ok;
}
void removeFile(const std::string &path) { DeleteFileW(toW(path).c_str()); }

std::string exePath()
{
    wchar_t b[MAX_PATH * 4]; const DWORD n = GetModuleFileNameW(nullptr, b, DWORD(sizeof b / sizeof *b));
    return toU8(std::wstring(b, n));
}

bool runVersionCheck(const std::string &path, std::string &err)
{
    std::wstring cmd = L"\"" + toW(path) + L"\" --version", app = toW(path);
    STARTUPINFOW si{}; si.cb = sizeof si; PROCESS_INFORMATION pi{};
    if (!CreateProcessW(app.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) { err = "não iniciou (erro " + std::to_string(GetLastError()) + ")"; return false; }
    const DWORD w = WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = 1; if (w == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code); else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    if (w != WAIT_OBJECT_0) { err = "não respondeu"; return false; }
    if (code != 0) { err = "código de saída " + std::to_string(code); return false; }
    return true;
}

bool installOver(const std::string &staged, const std::string &exe, std::string &err)
{
    const std::wstring wst = toW(staged), wexe = toW(exe), wold = toW(exe + ".old");
    DeleteFileW(wold.c_str());
    if (!MoveFileExW(wexe.c_str(), wold.c_str(), MOVEFILE_REPLACE_EXISTING)) { err = "sem permissão na pasta do programa (erro " + std::to_string(GetLastError()) + ")"; return false; }
    if (!MoveFileExW(wst.c_str(), wexe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        err = "erro " + std::to_string(GetLastError());
        MoveFileExW(wold.c_str(), wexe.c_str(), MOVEFILE_REPLACE_EXISTING);   // desfaz: o programa antigo continua no lugar
        return false;
    }
    return true;
}

void cleanupOld(const std::string &exe)
{
    removeFile(exe + ".old"); removeFile(exe + ".new"); removeFile(exe + ".manifest.tmp"); removeFile(exe + ".sig.tmp");
}

}} // namespace grv::plat
