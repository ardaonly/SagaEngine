// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Processes/ToolProcessSession.h"

#include <chrono>
#include <cstdlib>
#include <iostream>

int main()
{
    using namespace std::chrono_literals;
    SagaEditor::ToolProcessSessionOptions options;
    auto& request = options.process;
    request.executable = "/bin/sh";
    request.inheritEnvironment = false;
    request.environment = {{"SAGA_CHILD_ONLY", "child"}};
    request.arguments = {"-c", R"(printf '%s' "$SAGA_PARENT_ONLY/$SAGA_CHILD_ONLY/$DOTNET_CLI_UI_LANGUAGE")"};
    const auto result = SagaEditor::ToolProcessRunner{}.Run(request);
    if (!result.Succeeded() || result.standardOutput != "/child/en")
    {
        std::cerr << "Unexpected child environment or exit code " << result.exitCode << '\n';
        return 1;
    }

    // Acknowledge the closed input before testing the parent write. Keep the
    // child alive to distinguish a broken pipe from an already exited process.
    if (const auto* path = std::getenv("PATH")) request.environment["PATH"] = path;
    request.arguments = {"-c", R"(read -r line
exec 0<&-
printf '%s\n' "$SAGA_PARENT_ONLY/$SAGA_CHILD_ONLY/$line"
exec sleep 10)"};
    SagaEditor::ToolProcessSession session;
    if (!session.Start(options) || !session.WriteLine("ping") ||
        session.ReadLine(5s) != "/child/ping" ||
        session.State() != SagaEditor::ToolProcessSessionState::Running)
    {
        std::cerr << "Session handshake failed " << session.Diagnostic() << '\n';
        return 2;
    }
    if (session.WriteLine("closed"))
    {
        std::cerr << "A write to a closed pipe unexpectedly succeeded\n";
        return 3;
    }
    session.Shutdown(0ms);
    return 0;
}
