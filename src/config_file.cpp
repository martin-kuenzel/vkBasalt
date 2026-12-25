#include "config_file.hpp"

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <stdexcept>
#include <system_error>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vkBasalt
{
    namespace
    {
        namespace fs = std::filesystem;

        struct FileLine
        {
            std::string text;
            std::string ending; // the last line might not be terminated
        };

        std::vector<FileLine> splitLines(const std::string& content)
        {
            std::vector<FileLine> lines;
            for (size_t begin = 0; begin < content.size();)
            {
                size_t end    = std::min(content.find('\n', begin), content.size());
                size_t next   = std::min(end + 1, content.size());
                size_t length = end - begin;
                if (length > 0 && content[end - 1] == '\r')
                    length--;
                lines.push_back({content.substr(begin, length), content.substr(begin + length, next - begin - length)});
                begin = next;
            }
            return lines;
        }

        std::map<std::string, std::string> readOptions(const std::vector<FileLine>& lines)
        {
            std::map<std::string, std::string> options;
            for (const FileLine& line : lines)
            {
                ConfigLine parsed = parseConfigLine(line.text);
                if (parsed.isOption())
                    options[parsed.key] = parsed.value;
            }
            return options;
        }

        std::string getValue(const std::map<std::string, std::string>& options, const std::string& key)
        {
            auto found = options.find(key);
            return found != options.end() ? found->second : "";
        }

        std::string quote(const std::string& text)
        {
            return text.find_first_of(" \t\r#=") != std::string::npos ? '"' + text + '"' : text;
        }

        void replaceValue(std::string& line, const ConfigLine& parsed, const std::string& value)
        {
            constexpr const char* whitespace = " \t";

            size_t begin = line.find_first_not_of(whitespace, parsed.valueBegin);
            if (begin >= parsed.valueEnd) // there is no value yet
            {
                begin = std::min(parsed.valueBegin + 1, parsed.valueEnd);
                line.insert(begin, begin < line.size() && line[begin] == '#' ? value + ' ' : value);
                return;
            }
            size_t end = line.find_last_not_of(whitespace, parsed.valueEnd - 1) + 1;
            line.replace(begin, end - begin, value);
        }

        [[noreturn]] void fail(const std::string& reason)
        {
            throw std::runtime_error(reason);
        }

        [[noreturn]] void failErrno(const std::string& reason)
        {
            fail(reason + ": " + std::generic_category().message(errno));
        }

        class File
        {
        public:
            explicit File(int fd) : fd(fd)
            {
            }
            File(const File&)            = delete;
            File& operator=(const File&) = delete;
            ~File()
            {
                if (fd >= 0)
                    close(fd);
            }
            int get() const
            {
                return fd;
            }

        private:
            int fd;
        };

        std::string readFile(const std::string& fileName)
        {
            // a FIFO or a device could block the game
            File        file(open(fileName.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
            struct stat status;
            if (file.get() < 0 || fstat(file.get(), &status) != 0)
                failErrno("can't read " + fileName);
            if (!S_ISREG(status.st_mode))
                fail(fileName + " is not a regular file");

            std::string content;
            char        buffer[4096];
            ssize_t     size;
            while ((size = read(file.get(), buffer, sizeof(buffer))) != 0)
            {
                if (size > 0)
                    content.append(buffer, size);
                else if (errno != EINTR)
                    failErrno("can't read " + fileName);
            }
            return content;
        }

        // root can write files that are marked as read-only, but shouldn't do it here
        bool isWritable(const std::string& path)
        {
            struct stat status;
            return stat(path.c_str(), &status) == 0 && (status.st_mode & 0222) != 0 && faccessat(AT_FDCWD, path.c_str(), W_OK, AT_EACCESS) == 0;
        }

        std::string getDirectory(const std::string& fileName)
        {
            return fs::path(fileName).parent_path().string();
        }

        // The reason why the existing file can't be changed or an empty string. The file is replaced, so that needs a writable directory.
        std::string checkFile(const std::string& fileName, const std::vector<std::string>& systemFileNames)
        {
            std::error_code error;
            for (const std::string& systemFileName : systemFileNames)
            {
                if (fs::equivalent(fileName, systemFileName, error))
                    return fileName + " is used by the whole system";
            }

            std::string target = fs::canonical(fileName, error).string();
            if (error)
                return "can't find " + fileName + ": " + error.message();
            if (!fs::is_regular_file(target, error))
                return fileName + " is not a regular file";
            if (!isWritable(target))
                return fileName + " is read-only";
            if (!isWritable(getDirectory(target)))
                return "the directory of " + fileName + " is read-only";
            return "";
        }

        // Either the whole content gets written or the old file stays. pStatus is the one of the old file or null if there is none.
        void writeFile(const std::string& fileName, const std::string& content, const struct stat* pStatus)
        {
            std::string tempName;
            int         fd = -1;
            for (int i = 0; fd < 0 && i < 100; i++)
            {
                tempName = fileName + ".tmp" + std::to_string(getpid()) + "-" + std::to_string(i);
                fd       = open(tempName.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, pStatus ? 0600 : 0666);
                if (fd < 0 && errno != EEXIST)
                    break;
            }
            if (fd < 0)
                failErrno("can't create a file in " + getDirectory(fileName));

            try
            {
                {
                    File file(fd);
                    if (pStatus)
                    {
                        // a different owner is only possible as root
                        if (fchown(fd, pStatus->st_uid, pStatus->st_gid) != 0 && errno != EPERM)
                            failErrno("can't set the owner of " + tempName);
                        if (fchmod(fd, pStatus->st_mode & 07777) != 0)
                            failErrno("can't set the permissions of " + tempName);
                    }
                    for (size_t written = 0; written < content.size();)
                    {
                        ssize_t size = write(fd, content.data() + written, content.size() - written);
                        if (size > 0)
                            written += size;
                        else if (size == 0 || errno != EINTR)
                            failErrno("can't write " + tempName);
                    }
                    if (fsync(fd) != 0)
                        failErrno("can't write " + tempName);
                }
                if (rename(tempName.c_str(), fileName.c_str()) != 0)
                    failErrno("can't replace " + fileName);
            }
            catch (...)
            {
                unlink(tempName.c_str());
                throw;
            }

            File directory(open(getDirectory(fileName).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
            if (directory.get() >= 0)
                fsync(directory.get());
        }

        void createUserFile(const std::string& fileName, const std::string& content)
        {
            if (fileName.empty())
                fail("the home directory is unknown");

            // It isn't the loaded file, so it is new, broken or unreadable. A symlink without a target counts as well.
            std::error_code error;
            if (fs::exists(fs::symlink_status(fileName, error)))
                fail(fileName + " exists, but was not loaded");

            fs::create_directories(getDirectory(fileName), error);
            if (error)
                fail("can't create " + getDirectory(fileName) + ": " + error.message());
            writeFile(fileName, content, nullptr);
        }
    } // namespace

    bool ConfigLine::isOption() const
    {
        return !key.empty() && !value.empty();
    }

    ConfigLine parseConfigLine(const std::string& line)
    {
        ConfigLine result;

        bool   inQuotes = false;
        size_t i        = 0;
        for (; i < line.size(); i++)
        {
            char nextChar = line[i];
            if (nextChar == '"')
            {
                inQuotes = !inQuotes;
                continue;
            }
            if (!inQuotes)
            {
                if (nextChar == '#')
                    break;
                if (nextChar == ' ' || nextChar == '\t')
                    continue;
                if (nextChar == '=')
                {
                    if (!result.hasEquals)
                        result.valueBegin = i + 1;
                    result.hasEquals = true;
                    continue;
                }
            }
            (result.hasEquals ? result.value : result.key) += nextChar;
        }
        result.valueEnd = i;
        return result;
    }

    std::string setConfigOptions(const std::string& content, const std::map<std::string, std::string>& options)
    {
        std::vector<FileLine>              lines      = splitLines(content);
        std::map<std::string, std::string> oldOptions = readOptions(lines);
        std::string                        ending     = !lines.empty() && lines[0].ending == "\r\n" ? "\r\n" : "\n";

        for (const auto& [key, value] : options)
        {
            if (getValue(oldOptions, key) == value)
                continue;

            // the last one that isn't empty is effective
            FileLine* pLine   = nullptr;
            bool      isEmpty = true;
            for (FileLine& line : lines)
            {
                ConfigLine parsed = parseConfigLine(line.text);
                if (parsed.key != key || !parsed.hasEquals)
                    continue;
                if (value.empty() && parsed.isOption())
                    replaceValue(line.text, parsed, "");
                if (isEmpty || parsed.isOption())
                    pLine = &line;
                isEmpty = isEmpty && !parsed.isOption();
            }
            if (value.empty())
                continue;

            if (pLine)
            {
                replaceValue(pLine->text, parseConfigLine(pLine->text), quote(value));
                continue;
            }
            if (!lines.empty() && !lines.back().ending.ends_with('\n'))
                lines.back().ending = ending;
            lines.push_back({quote(key) + " = " + quote(value), ending});
        }

        std::string result;
        for (const FileLine& line : lines)
        {
            result += line.text + line.ending;
        }

        // e.g. there is no way to write a quote
        std::map<std::string, std::string> newOptions = readOptions(splitLines(result));
        for (const auto& [key, value] : options)
        {
            if (getValue(newOptions, key) != value)
                fail("the value of " + key + " can't be written");
        }
        return result;
    }

    std::string saveConfigFile(const ConfigLocation& location, const std::map<std::string, std::string>& options)
    {
        if (location.fileName.empty())
        {
            createUserFile(location.userFileName, setConfigOptions("", options));
            return location.userFileName;
        }

        // it might have been changed since it was loaded
        std::string content = readFile(location.fileName);
        std::string changed = setConfigOptions(content, options);

        std::string problem = checkFile(location.fileName, location.systemFileNames);
        if (problem.empty())
        {
            // the target of a symlink, so that the link itself is kept
            std::string target = fs::canonical(location.fileName).string();
            struct stat status;
            if (stat(target.c_str(), &status) != 0)
                failErrno("can't read " + target);
            if (changed != content)
                writeFile(target, changed, &status);
            return location.fileName;
        }

        if (location.overridesUserFile)
            fail(problem);
        createUserFile(location.userFileName, changed);
        return location.userFileName;
    }
} // namespace vkBasalt
