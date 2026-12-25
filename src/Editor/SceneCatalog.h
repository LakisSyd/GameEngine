#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "Json/json.hpp"

// Список карт для окна Load Scene. Каталог проверяет схему JSON, чтобы рядом
// со сценами случайно не появились профили оружия или отчёты Battle QA.
namespace SceneCatalog
{
    struct Entry
    {
        std::string name;
        std::string path;
    };

    inline std::vector<Entry> Discover(const std::filesystem::path& directory)
    {
        std::vector<Entry> scenes;
        std::error_code error;
        std::filesystem::directory_iterator files(directory, error);
        if (error)
            return scenes;

        for (const auto& file : files)
        {
            if (!file.is_regular_file(error) || error ||
                file.path().extension() != ".json")
            {
                error.clear();
                continue;
            }
            std::ifstream input(file.path());
            if (!input)
                continue;
            // Файл может быть временно недописан редактором. В таком случае
            // пропускаем его и позволяем пользователю нажать Refresh позже.
            const auto data = nlohmann::json::parse(input, nullptr, false);
            if (!data.is_object() || !data.contains("objects") ||
                !data["objects"].is_array() || !data.contains("scene_name"))
                continue;
            scenes.push_back({file.path().stem().string(),
                file.path().generic_string()});
        }
        std::sort(scenes.begin(), scenes.end(),
            [](const Entry& a, const Entry& b)
            {
                auto lower = [](std::string value)
                {
                    std::transform(value.begin(), value.end(), value.begin(),
                        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                    return value;
                };
                return lower(a.name) < lower(b.name);
            });
        return scenes;
    }
}
