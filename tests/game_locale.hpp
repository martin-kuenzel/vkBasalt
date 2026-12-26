#ifndef GAME_LOCALE_HPP_INCLUDED
#define GAME_LOCALE_HPP_INCLUDED

#include <cctype>
#include <clocale>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <locale>
#include <string>

// Changes the locale for the functions of C as a game could do it, until the object is destroyed.
// Most machines that run the tests have no other locales, so it is generated if possible.
class GameLocale
{
public:
    GameLocale(const GameLocale&) = delete;
    ~GameLocale()
    {
        std::setlocale(LC_ALL, "C");
    }

protected:
    GameLocale(std::initializer_list<const char*> installedNames, const std::string& generatedName, bool (*isWanted)())
    {
        for (const char* name : installedNames)
        {
            if (std::setlocale(LC_ALL, name) && isWanted())
                return;
        }
        if (!setGenerated(generatedName) || !isWanted())
            std::setlocale(LC_ALL, "C");
    }

private:
    static bool setGenerated(const std::string& name)
    {
        std::string directory = (std::filesystem::temp_directory_path() / "vkbasalt_locale_XXXXXX").string();
        if (!mkdtemp(directory.data()))
            return false;

        // The caller checks the result. The locale stays usable without its files.
        std::string command = "localedef -i " + name + " -f UTF-8 '" + directory + "/" + name + ".UTF-8' > /dev/null 2>&1";
        bool        success = false;
        if (std::system(command.c_str()) != -1)
        {
            const char* pOldPath = std::getenv("LOCPATH");
            std::string oldPath  = pOldPath ? pOldPath : "";
            setenv("LOCPATH", directory.c_str(), 1);
            success = std::setlocale(LC_ALL, (name + ".UTF-8").c_str());
            if (pOldPath)
                setenv("LOCPATH", oldPath.c_str(), 1);
            else
                unsetenv("LOCPATH");
        }
        std::filesystem::remove_all(directory);
        return success;
    }
};

// Numbers are written like 1.234,5
class CommaLocale : public GameLocale
{
public:
    CommaLocale() :
        GameLocale(
            {"de_DE.UTF-8", "fr_FR.UTF-8", "es_ES.UTF-8", "it_IT.UTF-8", "pl_PL.UTF-8", "ru_RU.UTF-8", "pt_BR.UTF-8", "de_DE"}, "de_DE", isActive),
        // for the streams of C++, this needs no installed locale
        previous(std::locale::global(std::locale(std::locale::classic(), new Punctuation)))
    {
        if (!isActive())
            std::cout << "note: found no locale with a decimal comma, only the one of the C++ streams is tested" << std::endl;
    }
    ~CommaLocale()
    {
        std::locale::global(previous);
    }

    static bool isActive()
    {
        return std::strcmp(std::localeconv()->decimal_point, ",") == 0;
    }

private:
    struct Punctuation : std::numpunct<char>
    {
        char do_decimal_point() const override
        {
            return ',';
        }
        char do_thousands_sep() const override
        {
            return '.';
        }
        std::string do_grouping() const override
        {
            return "\3";
        }
    };

    std::locale previous;
};

// The upper case of i is not I
class TurkishLocale : public GameLocale
{
public:
    TurkishLocale() : GameLocale({"tr_TR.UTF-8", "az_AZ.UTF-8", "tr_TR"}, "tr_TR", isActive)
    {
        if (!isActive())
            std::cout << "note: found no Turkish locale, it is not tested" << std::endl;
    }

    static bool isActive()
    {
        return std::toupper('i') != 'I';
    }
};

#endif // GAME_LOCALE_HPP_INCLUDED
