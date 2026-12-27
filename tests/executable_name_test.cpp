#include "executable_name.hpp"

#include <cstdlib>
#include <iostream>

#define CHECK(condition) \
    if (!(condition)) \
    { \
        std::cerr << __FILE__ << ":" << __LINE__ << ": " << #condition << std::endl; \
        std::exit(1); \
    }

using namespace vkBasalt;

int main()
{
    // native programs, the arguments and the name of the thread don't matter
    CHECK(findExecutableName("/usr/bin/vkcube", {"vkcube"}, "vkcube") == "vkcube");
    CHECK(findExecutableName("/games/My Game/game.x86_64", {"/other/tool.exe"}, "GameThread") == "game.x86_64");
    CHECK(findExecutableName("/usr/bin/game (deleted)", {}, "game") == "game");
    CHECK(findExecutableName("", {}, "") == "");

    // wine
    const std::string wine = "/opt/proton/files/bin/wine64-preloader";
    CHECK(findExecutableName(wine, {"Z:\\games\\My Game\\Game.exe", "-dx12"}, "GameThread") == "Game.exe");
    CHECK(findExecutableName("/usr/bin/wine", {"wine", "/home/user/GAME.EXE", "other.exe"}, "wine") == "GAME.EXE");
    CHECK(findExecutableName(wine, {"C:\\a.exe\\LongNameOfTheGame.exe"}, "LongNameOfTheGa") == "LongNameOfTheGame.exe");
    CHECK(findExecutableName(wine, {"C:\\game"}, "game.exe") == "game.exe");
    CHECK(findExecutableName(wine, {".exe"}, "GameThread") == "wine64-preloader");

    CHECK(getExecutableName() == "executable_name_test");
    return 0;
}
