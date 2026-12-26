// SPDX-License-Identifier: MPL-2.0

#include "RuntimePlayWarnings.h"

#include <cstdio>
#include <fstream>
#include <system_error>

namespace SagaRuntimeApp
{

RuntimePlayWarnings& RuntimePlayWarnings::Game()
{
    static RuntimePlayWarnings warnings;
    return warnings;
}

void RuntimePlayWarnings::Open(const std::filesystem::path& file)
{
    std::scoped_lock lock(mutex_);
    file_ = file;
    if (file_.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(file_.parent_path(), error);
    // Empty, so the editor never shows a warning from an earlier run.
    std::ofstream(file_, std::ios::binary | std::ios::trunc).flush();
}

bool RuntimePlayWarnings::Report(const std::string_view area, std::string code,
                                 std::string message, std::string subject)
{
    std::scoped_lock lock(mutex_);
    if (reported_.size() >= MaximumWarnings || !said_.insert(message).second) return false;
    std::fprintf(stdout, "[%.*s] %s\n", static_cast<int>(area.size()), area.data(), message.c_str());
    std::fflush(stdout);
    SagaRuntime::Play::RuntimeDiagnostic warning{std::move(code), std::move(message), std::move(subject)};
    if (!file_.empty())
    {
        // Appended and flushed one line at a time: the editor reads whole
        // lines while the game runs.
        std::ofstream out(file_, std::ios::binary | std::ios::app);
        out << SagaRuntime::Play::SerializePlayWarningLine(warning);
        out.flush();
    }
    reported_.push_back(std::move(warning));
    return true;
}

std::vector<SagaRuntime::Play::RuntimeDiagnostic> RuntimePlayWarnings::Reported() const
{
    std::scoped_lock lock(mutex_);
    return reported_;
}

void RuntimePlayWarnings::Reset()
{
    std::scoped_lock lock(mutex_);
    file_.clear();
    said_.clear();
    reported_.clear();
}

bool WarnPlay(const std::string_view area, std::string code, std::string message, std::string subject)
{
    return RuntimePlayWarnings::Game().Report(area, std::move(code), std::move(message), std::move(subject));
}

} // namespace SagaRuntimeApp
