/* Run a private compiler by its absolute path. Preserve all quoted arguments. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>
#include <stdio.h>

int wmain(void) {
    static wchar_t file[32768], tool[32768], command[32768];
    DWORD n = GetModuleFileNameW(NULL, file, 32768);
    if (!n || n >= 32768) return 1;
    const wchar_t *name = wcsrchr(file, L'\\');
    if (!name) return 1;
    const wchar_t *flags = wcsncmp(++name, L"ld.lld", 6) == 0 ? L" -m aarch64elf" : L"";
    wchar_t key[128];
    if (swprintf(key, 128, L"PECTIN_TOOL_%ls", name) < 0) return 1;
    n = GetEnvironmentVariableW(key, tool, 32768);
    if (!n || n >= 32768) return 1;
    const wchar_t *tail = GetCommandLineW();
    if (*tail == L'"') {
        tail = wcschr(tail + 1, L'"');
        if (!tail) return 1;
        ++tail;
    } else {
        tail += wcscspn(tail, L" \t");
    }
    if (swprintf(command, 32768, L"\"%ls\"%ls%ls", tool, flags, tail) < 0) return 1;
    STARTUPINFOW startup = {0};
    PROCESS_INFORMATION child = {0};
    startup.cb = sizeof(startup);
    GetStartupInfoW(&startup);
    if (!CreateProcessW(tool, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &child)) {
        fwprintf(stderr, L"Cannot launch %ls (%lu)\n", tool, GetLastError());
        return 1;
    }
    CloseHandle(child.hThread);
    DWORD code = 1;
    if (WaitForSingleObject(child.hProcess, INFINITE) == WAIT_OBJECT_0)
        GetExitCodeProcess(child.hProcess, &code);
    CloseHandle(child.hProcess);
    return (int)code;
}
