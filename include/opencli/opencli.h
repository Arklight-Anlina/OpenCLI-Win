#ifndef OPENCLI_OPENCLI_H
#define OPENCLI_OPENCLI_H

/*
 * OpenCLI public C ABI.
 *
 * The shared library (opencli_core.dll) owns the shell runtime: parser,
 * executor, built-in commands, Markdown renderer, JSON formatter, themes,
 * completion and history.  All strings crossing this ABI are UTF-8.
 */

#include <stddef.h>

#if defined(_WIN32)
#  if defined(OPENCLI_BUILDING)
#    define OPENCLI_API __declspec(dllexport)
#  else
#    define OPENCLI_API __declspec(dllimport)
#  endif
#else
#  define OPENCLI_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define OPENCLI_VERSION_STRING "1.0.0"

typedef struct ocl_runtime ocl_runtime;

/* Receives UTF-8 bytes from stdout and stderr, in order. */
typedef void (*ocl_write_callback)(const char* data, size_t length, void* user_data);

/* Library version, e.g. "1.0.0". Static storage. */
OPENCLI_API const char* ocl_version(void);

OPENCLI_API ocl_runtime* ocl_create(void);
OPENCLI_API void ocl_destroy(ocl_runtime* rt);

/* Output goes to stdout when no callback is installed. */
OPENCLI_API void ocl_set_output(ocl_runtime* rt, ocl_write_callback callback, void* user_data);

/* Colour: 1 = ANSI 24-bit colour, 0 = plain text. Width: columns, clamped to 20..500. */
OPENCLI_API void ocl_set_color(ocl_runtime* rt, int enabled);
OPENCLI_API void ocl_set_width(ocl_runtime* rt, int columns);

/* Themes: "aurora" (default), "ember", "mono". Returns 1 on success, 0 if unknown. */
OPENCLI_API int ocl_set_theme(ocl_runtime* rt, const char* name);
OPENCLI_API const char* ocl_theme_name(ocl_runtime* rt);

/*
 * Execute source text (one or more statements, including multi-line Flow blocks).
 * Returns the exit status of the last statement.  "exit N" sets the exit flag;
 * call ocl_should_exit()/ocl_exit_code() and ocl_reset_exit() afterwards.
 */
OPENCLI_API int ocl_execute(ocl_runtime* rt, const char* source);
OPENCLI_API int ocl_execute_file(ocl_runtime* rt, const char* path);

OPENCLI_API int ocl_should_exit(ocl_runtime* rt);
OPENCLI_API int ocl_exit_code(ocl_runtime* rt);
OPENCLI_API void ocl_reset_exit(ocl_runtime* rt);

/* Human-readable diagnostic for the most recent runtime-level failure (never NULL). */
OPENCLI_API const char* ocl_last_error(ocl_runtime* rt);

OPENCLI_API const char* ocl_get_cwd(ocl_runtime* rt);
OPENCLI_API int ocl_set_cwd(ocl_runtime* rt, const char* path);

/* Positional script arguments: $0 is the script name, $1.. are arguments. */
OPENCLI_API void ocl_set_args(ocl_runtime* rt, int argc, const char* const* argv);

/* History persistence.  Setting a file loads existing entries and saves new ones. */
OPENCLI_API void ocl_set_history_file(ocl_runtime* rt, const char* path);
OPENCLI_API int ocl_history_count(ocl_runtime* rt);
OPENCLI_API const char* ocl_history_get(ocl_runtime* rt, int index); /* 0 = oldest */
OPENCLI_API void ocl_history_add(ocl_runtime* rt, const char* line);
OPENCLI_API void ocl_history_clear(ocl_runtime* rt);

/*
 * Tab completion for the line editor.
 * Returns newline-separated candidates (owned by rt, valid until the next API call).
 * replace_start/replace_end are byte offsets in line to replace on a single match.
 */
OPENCLI_API const char* ocl_complete(ocl_runtime* rt, const char* line, int cursor,
                                     int* replace_start, int* replace_end);

/* Two-line, theme-coloured prompt without a trailing newline (owned by rt). */
OPENCLI_API const char* ocl_prompt(ocl_runtime* rt);

/* Built-ins registry: newline-separated names, owned by rt. */
OPENCLI_API const char* ocl_builtin_names(ocl_runtime* rt);
/* Skill/action names that start with '/', newline-separated, owned by rt. */
OPENCLI_API const char* ocl_action_names(ocl_runtime* rt);

#ifdef __cplusplus
} /* extern "C" */

#include <functional>
#include <string>
#include <vector>

namespace opencli {

/* Thin RAII C++ facade over the C ABI. */
class Runtime {
public:
    using OutputFn = std::function<void(const std::string&)>;

    Runtime() : handle_(ocl_create()) {}
    explicit Runtime(OutputFn output) : Runtime() { setOutput(std::move(output)); }
    ~Runtime() { if (handle_) ocl_destroy(handle_); }
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    ocl_runtime* handle() const { return handle_; }
    void setOutput(OutputFn output) {
        output_ = std::move(output);
        ocl_set_output(handle_, &Runtime::trampoline, this);
    }
    void setColor(bool enabled) { ocl_set_color(handle_, enabled ? 1 : 0); }
    void setWidth(int columns) { ocl_set_width(handle_, columns); }
    bool setTheme(const std::string& name) { return ocl_set_theme(handle_, name.c_str()) != 0; }
    std::string themeName() const { return ocl_theme_name(handle_); }
    int execute(const std::string& source) { return ocl_execute(handle_, source.c_str()); }
    int executeFile(const std::string& path) { return ocl_execute_file(handle_, path.c_str()); }
    bool shouldExit() const { return ocl_should_exit(handle_) != 0; }
    int exitCode() const { return ocl_exit_code(handle_); }
    void resetExit() { ocl_reset_exit(handle_); }
    std::string lastError() const { return ocl_last_error(handle_); }
    std::string cwd() const { return ocl_get_cwd(handle_); }
    bool setCwd(const std::string& path) { return ocl_set_cwd(handle_, path.c_str()) != 0; }
    void setArgs(const std::vector<std::string>& args) {
        std::vector<const char*> raw;
        raw.reserve(args.size());
        for (const auto& a : args) raw.push_back(a.c_str());
        ocl_set_args(handle_, static_cast<int>(raw.size()), raw.empty() ? nullptr : raw.data());
    }
    void setHistoryFile(const std::string& path) { ocl_set_history_file(handle_, path.c_str()); }
    int historyCount() const { return ocl_history_count(handle_); }
    std::string historyGet(int index) const { return ocl_history_get(handle_, index); }
    void historyAdd(const std::string& line) { ocl_history_add(handle_, line.c_str()); }
    void historyClear() { ocl_history_clear(handle_); }
    std::string complete(const std::string& line, int cursor, int& replaceStart, int& replaceEnd) const {
        return ocl_complete(handle_, line.c_str(), cursor, &replaceStart, &replaceEnd);
    }
    std::string prompt() const { return ocl_prompt(handle_); }
    std::string builtinNames() const { return ocl_builtin_names(handle_); }
    std::string actionNames() const { return ocl_action_names(handle_); }

private:
    static void trampoline(const char* data, size_t len, void* user) {
        auto* self = static_cast<Runtime*>(user);
        if (self->output_) self->output_(std::string(data, len));
    }
    ocl_runtime* handle_ = nullptr;
    OutputFn output_;
};

} // namespace opencli
#endif /* __cplusplus */

#endif /* OPENCLI_OPENCLI_H */
