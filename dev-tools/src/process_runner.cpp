#include "detail/process_runner.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace arpg::tools::detail {
namespace {

constexpr std::size_t max_process_output_bytes = std::size_t{1024U} * 1024U;

void append_bounded_output(ProcessResult& result, const char* data, const std::size_t size,
                           bool& output_limit_exceeded) {
    const auto available =
        result.output.size() < max_process_output_bytes ? max_process_output_bytes - result.output.size() : 0U;
    result.output.append(data, std::min(size, available));
    output_limit_exceeded = output_limit_exceeded || size > available;
}

} // namespace

#if defined(_WIN32)
namespace {

[[nodiscard]] auto widen(const std::string_view text) -> std::wstring {
    if (text.empty()) {
        return {};
    }
    const auto count =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (count <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    static_cast<void>(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                          result.data(), count));
    return result;
}

void append_quoted(std::wstring& command, const std::wstring_view argument) {
    command.push_back(L'"');
    std::size_t backslashes = 0U;
    for (const auto character : argument) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        if (character == L'"') {
            command.append(backslashes * 2U + 1U, L'\\');
            command.push_back(L'"');
            backslashes = 0U;
            continue;
        }
        command.append(backslashes, L'\\');
        backslashes = 0U;
        command.push_back(character);
    }
    command.append(backslashes * 2U, L'\\');
    command.push_back(L'"');
}

} // namespace
#endif

auto run_process(const std::string_view executable,
                 const std::vector<std::string>& arguments) -> assets::AssetResult<ProcessResult> {
    try {
#if defined(_WIN32)
        SECURITY_ATTRIBUTES attributes{
            .nLength = sizeof(SECURITY_ATTRIBUTES), .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
        HANDLE read_pipe{};
        HANDLE write_pipe{};
        if (CreatePipe(&read_pipe, &write_pipe, &attributes, 0) == FALSE) {
            return assets::AssetResult<ProcessResult>::failure(assets::AssetErrorCode::io_failure,
                                                               "failed to create child-process output pipe");
        }
        if (SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0) == FALSE) {
            CloseHandle(read_pipe);
            CloseHandle(write_pipe);
            return assets::AssetResult<ProcessResult>::failure(assets::AssetErrorCode::io_failure,
                                                               "failed to configure child-process output pipe");
        }
        std::wstring command;
        append_quoted(command, widen(executable));
        for (const auto& argument : arguments) {
            command.push_back(L' ');
            append_quoted(command, widen(argument));
        }
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = write_pipe;
        startup.hStdError = write_pipe;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        PROCESS_INFORMATION process{};
        const auto created = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                            nullptr, &startup, &process);
        CloseHandle(write_pipe);
        if (created == FALSE) {
            CloseHandle(read_pipe);
            return assets::AssetResult<ProcessResult>::failure(assets::AssetErrorCode::io_failure,
                                                               "failed to start child process");
        }
        ProcessResult result;
        bool output_limit_exceeded = false;
        std::array<char, 4096U> buffer{};
        DWORD count{};
        while (ReadFile(read_pipe, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) != FALSE &&
               count != 0U) {
            append_bounded_output(result, buffer.data(), static_cast<std::size_t>(count), output_limit_exceeded);
        }
        const auto wait_result = WaitForSingleObject(process.hProcess, INFINITE);
        DWORD exit_code{};
        const auto exit_result = GetExitCodeProcess(process.hProcess, &exit_code);
        result.exit_code = static_cast<int>(exit_code);
        CloseHandle(read_pipe);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        if (wait_result != WAIT_OBJECT_0 || exit_result == FALSE) {
            return assets::AssetResult<ProcessResult>::failure(assets::AssetErrorCode::io_failure,
                                                               "failed to collect child-process status");
        }
        if (output_limit_exceeded) {
            return assets::AssetResult<ProcessResult>::failure(assets::AssetErrorCode::safety_limit_exceeded,
                                                               "child-process output exceeds the M5 safety limit");
        }
        return assets::AssetResult<ProcessResult>::success(std::move(result));
#else
        std::array<int, 2U> pipe_descriptors{};
        if (pipe(pipe_descriptors.data()) != 0) {
            return assets::AssetResult<ProcessResult>::failure(assets::AssetErrorCode::io_failure,
                                                               "failed to create child-process output pipe");
        }
        posix_spawn_file_actions_t actions{};
        const auto actions_initialized = posix_spawn_file_actions_init(&actions) == 0;
        if (!actions_initialized ||
            posix_spawn_file_actions_adddup2(&actions, pipe_descriptors[1], STDOUT_FILENO) != 0 ||
            posix_spawn_file_actions_adddup2(&actions, pipe_descriptors[1], STDERR_FILENO) != 0 ||
            posix_spawn_file_actions_addclose(&actions, pipe_descriptors[0]) != 0 ||
            posix_spawn_file_actions_addclose(&actions, pipe_descriptors[1]) != 0) {
            if (actions_initialized) {
                posix_spawn_file_actions_destroy(&actions);
            }
            close(pipe_descriptors[0]);
            close(pipe_descriptors[1]);
            return assets::AssetResult<ProcessResult>::failure(assets::AssetErrorCode::io_failure,
                                                               "failed to prepare child process");
        }
        std::vector<std::string> storage;
        storage.reserve(arguments.size() + 1U);
        storage.emplace_back(executable);
        storage.insert(storage.end(), arguments.begin(), arguments.end());
        std::vector<char*> argv;
        argv.reserve(storage.size() + 1U);
        for (auto& argument : storage) {
            argv.push_back(argument.data());
        }
        argv.push_back(nullptr);
        pid_t process{};
        const auto spawn_error =
            posix_spawnp(&process, storage.front().c_str(), &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        close(pipe_descriptors[1]);
        if (spawn_error != 0) {
            close(pipe_descriptors[0]);
            return assets::AssetResult<ProcessResult>::failure(assets::AssetErrorCode::io_failure,
                                                               "failed to start child process: " +
                                                                   std::string{strerror(spawn_error)});
        }
        ProcessResult result;
        bool output_limit_exceeded = false;
        std::array<char, 4096U> buffer{};
        bool read_failed = false;
        while (true) {
            const auto count = read(pipe_descriptors[0], buffer.data(), buffer.size());
            if (count > 0) {
                append_bounded_output(result, buffer.data(), static_cast<std::size_t>(count), output_limit_exceeded);
                continue;
            }
            if (count < 0 && errno == EINTR) {
                continue;
            }
            read_failed = count < 0;
            break;
        }
        close(pipe_descriptors[0]);
        int status{};
        pid_t waited{};
        do {
            waited = waitpid(process, &status, 0);
        } while (waited < 0 && errno == EINTR);
        if (read_failed || waited < 0) {
            return assets::AssetResult<ProcessResult>::failure(assets::AssetErrorCode::io_failure,
                                                               "failed to collect child-process output or status");
        }
        if (output_limit_exceeded) {
            return assets::AssetResult<ProcessResult>::failure(assets::AssetErrorCode::safety_limit_exceeded,
                                                               "child-process output exceeds the M5 safety limit");
        }
        result.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        return assets::AssetResult<ProcessResult>::success(std::move(result));
#endif
    } catch (const std::bad_alloc&) {
        return assets::AssetResult<ProcessResult>::failure(assets::AssetErrorCode::allocation_failure,
                                                           "child-process capture allocation failed");
    }
}

} // namespace arpg::tools::detail
