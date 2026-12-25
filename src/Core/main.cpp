#include "SystemClass.h"
#include <windows.h>
#include <crtdbg.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <limits>
#include <vector>

#pragma comment(lib, "Shell32.lib")

namespace
{
    std::string Utf8Argument(const std::wstring& argument)
    {
        const auto value = std::filesystem::path(argument).u8string();
        return std::string(value.begin(), value.end());
    }

    bool ReadBattleOptions(const std::vector<std::wstring>& args, NpcBattleOptions& options)
    {
        const auto number = [](const std::wstring& value, unsigned int& target) {
            if (value.empty() || value.find_first_not_of(L"0123456789") != std::wstring::npos)
                return false;
            wchar_t* end = nullptr;
            const auto parsed = std::wcstoull(value.c_str(), &end, 10);
            if (*end || parsed > (std::numeric_limits<unsigned int>::max)())
                return false;
            target = static_cast<unsigned int>(parsed);
            return true;
        };

        // Parsing belongs to the entry point. Normal desktop invocations
        // retain their existing flags and never initialize the batch harness.
        for (std::size_t i = 1; i < args.size(); ++i)
        {
            const auto& name = args[i];
            if (name == L"--npc-qa")
                continue;
            if (name == L"--realtime")
            {
                options.realtime = true;
                continue;
            }
            if (name == L"--player-target")
            {
                options.playerTarget = true;
                continue;
            }
            if (++i == args.size() || args[i].starts_with(L"--"))
                return false;

            const auto& value = args[i];
            if (name == L"--scene") options.scene = Utf8Argument(value);
            else if (name == L"--report") options.report = value;
            else if (name == L"--script") options.script = value;
            else if (name == L"--layout") options.layout = Utf8Argument(value);
            else if (name == L"--knowledge") options.knowledge = Utf8Argument(value);
            else if (name == L"--profile") options.profile = Utf8Argument(value);
            else
            {
                unsigned int* target = name == L"--seed" ? &options.seed
                    : name == L"--iridian" ? &options.iridian
                    : name == L"--sirius" ? &options.sirius
                    : name == L"--ticks" ? &options.ticks
                    : name == L"--hz" ? &options.hz : nullptr;
                if (!target || !number(value, *target))
                    return false;
            }
        }

        return !options.scene.empty() && !options.report.empty() &&
            options.iridian >= 1 && options.iridian <= 50 &&
            options.sirius <= 50 && (options.playerTarget || options.sirius >= 1) &&
            options.ticks >= 1 && options.ticks <= 120000 &&
            options.hz >= 15 && options.hz <= 120 &&
            (options.layout == "open" || options.layout == "occluded" || options.layout == "authored") &&
            (!options.playerTarget || options.layout == "authored") &&
            (options.knowledge == "unaware" || options.knowledge == "contact") &&
            (options.profile == "full" || options.profile == "minimal" ||
                options.profile == "squad" || options.profile == "authored");
    }
}
// 📌 WinMain — стандартная точка входа для оконных приложений Windows
// ⚙️ Параметры:
//   hInstance     — дескриптор текущего экземпляра приложения
//   hPrevInstance — всегда NULL в современных Windows (устаревший параметр)
//   pCmdLine      — командная строка запуска
//   nCmdShow      — как показать окно (све рнутое/развёрнутое)

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PSTR pCmdLine, int nCmdShow)
{
    int argumentCount = 0;
    LPWSTR* rawArguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    std::vector<std::wstring> arguments;
    if (rawArguments)
    {
        arguments.assign(rawArguments, rawArguments + argumentCount);
        LocalFree(rawArguments);
    }
    const bool battleMode = std::find(arguments.begin(), arguments.end(), L"--npc-qa") != arguments.end();
    NpcBattleOptions options;
    if (battleMode && !ReadBattleOptions(arguments, options))
    {
        std::fputs("Usage: --npc-qa [--scene PATH] [--report PATH] [--seed N] [--iridian 1..50] "
            "[--sirius 1..50] [--ticks 1..120000] [--hz 15..120] "
            "[--layout open|occluded|authored] [--knowledge unaware|contact] "
            "[--profile full|minimal|squad|authored] [--script PATH] [--player-target] [--realtime]\n", stderr);
        return 2;
    }

    // 💡 DPI Awareness — отключаем автоматическое масштабирование Windows
//    //    Без этого окно может "поплыть" на мониторах с высоким DPI (4K и т.д.)
//    //    Важно для точного контроля над размерами рендера в DirectX
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);

//    // 📌 Создаём основной объект системы — он управляет ВСЕМ приложением
//    // ⚙️ Используем стековый объект (не через new), чтобы избежать утечек памяти
//    //    даже при аварийном завершении (исключения, аварийные выходы)
   SystemClass system;
//
//    // 📌 Шаг 1: Инициализация — создаёт окно, подсистемы ввода и графики
    bool result = system.Initialize(battleMode ? &options : nullptr);
    if (result)
    {
        // 📌 Шаг 2: Главный цикл приложения — работает пока пользователь не выйдет
      result = system.Run();
           }

//    // 📌 Шаг 3: Очистка ресурсов — освобождает окно, устройства DirectX, память
//    // 💡 ВАЖНО: очистка вызывается ЯВНО, а не в деструкторе (см. systemclass.cpp)
    system.Shutdown();
    if (battleMode && !result)
        std::fputs("NPC battle run did not complete.\n", stderr);
//
    return result ? 0 : 1;
}
