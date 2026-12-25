#pragma once

#include <cstdint>
#include <string>

namespace vkBasalt
{
    uint32_t convertToKeySym(std::string key);
    bool     isKeyPressed(uint32_t ks);

    // Reports a key once when it goes down
    class KeyPress
    {
    public:
        KeyPress(const std::string& key);
        bool isNewPress();

    private:
        uint32_t keySymbol;
        bool     pressed = false;
    };
} // namespace vkBasalt
