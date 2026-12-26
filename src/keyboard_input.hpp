#pragma once

#include <cstdint>
#include <string>

namespace vkBasalt
{
    // Returns 0 if there is no such key
    uint32_t convertToKeySym(std::string key);
    bool     isKeyPressed(uint32_t ks);

    // Reports a key once when it goes down
    class KeyPress
    {
    public:
        KeyPress(const std::string& key);
        // An invalid key is never pressed
        bool isValid() const;
        bool isNewPress();

    private:
        uint32_t keySymbol;
        bool     pressed = false;
    };
} // namespace vkBasalt
