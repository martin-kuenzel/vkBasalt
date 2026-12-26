#ifndef COMMA_LOCALE_HPP_INCLUDED
#define COMMA_LOCALE_HPP_INCLUDED

#include <clocale>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <locale>
#include <string>

// As long as it exists, numbers are written like 1.234,5, as if the game had changed the locale.
class CommaLocale
{
public:
    CommaLocale()
    {
        // for the streams of C++, this needs no installed locale
        previous = std::locale::global(std::locale(std::locale::classic(), new Punctuation));

        // for the functions of C
        if (!setInstalledLocale() && !setGeneratedLocale())
            std::cout << "note: found no locale with a decimal comma, only the one of the C++ streams is tested" << std::endl;
    }
    CommaLocale(const CommaLocale&) = delete;
    ~CommaLocale()
    {
        std::setlocale(LC_ALL, "C");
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

    static bool setInstalledLocale()
    {
        for (const char* name : {"de_DE.UTF-8", "fr_FR.UTF-8", "es_ES.UTF-8", "it_IT.UTF-8", "pl_PL.UTF-8", "ru_RU.UTF-8", "pt_BR.UTF-8", "de_DE"})
        {
            if (std::setlocale(LC_ALL, name) && isActive())
                return true;
        }
        std::setlocale(LC_ALL, "C");
        return false;
    }

    static bool setGeneratedLocale()
    {
        std::string directory = (std::filesystem::temp_directory_path() / "vkbasalt_locale_XXXXXX").string();
        if (!mkdtemp(directory.data()))
            return false;

        // The result is checked below. The locale stays usable without its files.
        std::string command = "localedef -i de_DE -f UTF-8 '" + directory + "/de_DE.UTF-8' > /dev/null 2>&1";
        bool        success = false;
        if (std::system(command.c_str()) != -1)
        {
            const char* pOldPath = std::getenv("LOCPATH");
            std::string oldPath  = pOldPath ? pOldPath : "";
            setenv("LOCPATH", directory.c_str(), 1);
            success = std::setlocale(LC_ALL, "de_DE.UTF-8") && isActive();
            if (pOldPath)
                setenv("LOCPATH", oldPath.c_str(), 1);
            else
                unsetenv("LOCPATH");
        }
        std::filesystem::remove_all(directory);
        return success;
    }
};

#endif // COMMA_LOCALE_HPP_INCLUDED
