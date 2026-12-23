// SPDX-License-Identifier: MPL-2.0
/// @file SagaAppConfig.cpp
/// @brief Product startup configuration and distribution metadata loading.

#include "App/SagaAppConfig.h"

#include "SagaEngine/BuildVersion.h"

#include <nlohmann/json.hpp>

#include <fstream>
#include <sstream>

#ifndef SAGA_PRODUCT_PLATFORM
#define SAGA_PRODUCT_PLATFORM "unknown"
#endif

#ifndef SAGA_BUILTIN_BASIC_WORKSPACE_ROOT
#define SAGA_BUILTIN_BASIC_WORKSPACE_ROOT ""
#endif

namespace SagaProduct
{
namespace
{

[[nodiscard]] bool HasValue(int index, int argc) noexcept
{
    return index + 1 < argc;
}

[[nodiscard]] bool IsQtOptionWithValue(const std::string& arg) noexcept
{
    return arg == "--platform" || arg == "-platform" ||
        arg == "--style" || arg == "-style" ||
        arg == "--stylesheet" || arg == "-stylesheet";
}

[[nodiscard]] bool IsQtOptionWithInlineValue(const std::string& arg) noexcept
{
    return arg.rfind("--platform=", 0) == 0 ||
        arg.rfind("-platform=", 0) == 0 ||
        arg.rfind("--style=", 0) == 0 ||
        arg.rfind("-style=", 0) == 0 ||
        arg.rfind("--stylesheet=", 0) == 0 ||
        arg.rfind("-stylesheet=", 0) == 0;
}

[[nodiscard]] std::filesystem::path ResolveDefaultVersionInfo(
    const std::filesystem::path& executablePath)
{
    if (executablePath.empty())
    {
        return {};
    }
    return executablePath.parent_path().parent_path() / "version.json";
}

[[nodiscard]] std::filesystem::path ResolveDefaultBuiltInWorkspace(
    const std::filesystem::path& executablePath)
{
    if (!executablePath.empty())
    {
        const auto installed =
            executablePath.parent_path().parent_path() / "config" /
            "workspaces" / "basic";
        if (std::filesystem::exists(installed))
        {
            return installed;
        }
    }
    return SAGA_BUILTIN_BASIC_WORKSPACE_ROOT;
}

[[nodiscard]] std::vector<std::string> ReadStringArray(const nlohmann::json& json,
                                                       const char* key)
{
    std::vector<std::string> values;
    if (!json.contains(key) || !json[key].is_array())
    {
        return values;
    }
    for (const auto& item : json[key])
    {
        if (item.is_string())
        {
            values.push_back(item.get<std::string>());
        }
    }
    return values;
}

[[nodiscard]] std::string ReadString(const nlohmann::json& json,
                                     const char* key,
                                     std::string fallback)
{
    if (json.contains(key) && json[key].is_string())
    {
        return json[key].get<std::string>();
    }
    return fallback;
}

} // namespace

std::string SagaUsageText()
{
    return
        "Usage: Saga [<project.sagaproj>] [options]\n"
        "  --project <path>                  Open a project in the Saga workspace\n"
        "  --authoring-mode <quick-production|balanced|full-control> Work mode\n"
        "  --workspace <path|builtin:basic>  Product workspace root\n"
        "  --target <runtime|server>         Developer target preparation (server unsupported)\n"
        "  --package-manifest <path>         Startup package manifest for runtime targets\n"
        "  --validate-sagascript <.sagaproj> Compile project SagaScript sources\n"
        "  Package workflows: use 'sagapack stage' and 'sagapack publish-check'\n"
        "  --workflow-smoke                  Emit Product Shell workflow smoke report\n"
        "  --project <path>                  Project manifest for workflow smoke\n"
        "  --profile <id>                    Workflow smoke profile/view preset id\n"
        "  --workflow-report-out <path>      Workflow smoke report output path\n"
        "  --play-smoke                      Press Play once in --project, without a window\n"
        "  --play-report-out <path>          Where --play-smoke writes what happened\n"
        "  --local-workspace-transaction-smoke Emit local workspace transaction report\n"
        "  --local-workspace-presence-lock-smoke Emit local presence/lock metadata report\n"
        "  --local-workspace-review-smoke Emit local review/comment/audit metadata report\n"
        "  --local-workspace-role-smoke Emit local role/permission metadata report\n"
        "  --local-workspace-slice-smoke Emit local project slice visibility metadata report\n"
        "  --local-workspace-approval-gate-smoke Emit local approval/publish gate metadata report\n"
        "  --actor <id>                      Local workspace transaction actor id\n"
        "  --operation <kind>                Local workspace transaction operation kind\n"
        "  --transaction-report-out <path>   Local workspace transaction report output path\n"
        "  --lock-target <path>              Local report lock target artifact\n"
        "  --presence-lock-report-out <path> Local presence/lock report output path\n"
        "  --review-target <path>            Local report review target artifact\n"
        "  --comment <text>                  Local review/comment metadata text\n"
        "  --review-report-out <path>        Local review/audit report output path\n"
        "  --role <name>                     Local report role label\n"
        "  --permission <name>               Local report permission label\n"
        "  --role-report-out <path>          Local role/permission report output path\n"
        "  --slice <name>                    Local project slice label\n"
        "  --slice-target <path>             Local project slice target artifact\n"
        "  --slice-report-out <path>         Local project slice report output path\n"
        "  --gate-target <path>              Local approval gate target artifact\n"
        "  --approval-state <state>          Local approval evaluation state\n"
        "  --approval-gate-report-out <path> Local approval gate report output path\n"
        "  --version-info <path>             Distribution version.json path\n"
        "  --launcher-distribution-report <path> Read-only launcher distribution report override\n"
        "  --prepare-only                    Dev diagnostic: validate and print target prep\n"
        "  --version                         Print the build version and exit\n"
        "  --help                            Show this help\n";
}

SagaConfigResult ParseSagaAppConfig(int argc, char* argv[])
{
    SagaConfigResult result;
    result.ok = true;
    bool explicitAuthoringMode = false;

    if (argc > 0 && argv != nullptr && argv[0] != nullptr)
    {
        result.config.executablePath =
            std::filesystem::absolute(std::filesystem::path(argv[0]));
    }
    result.config.versionInfoPath =
        ResolveDefaultVersionInfo(result.config.executablePath);
    result.config.builtInWorkspaceRoot =
        ResolveDefaultBuiltInWorkspace(result.config.executablePath);

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i] ? argv[i] : "";
        if (arg == "--help" || arg == "-h" || arg == "--?")
        {
            result.config.showHelp = true;
            return result;
        }
        if (arg == "--version")
        {
            result.config.showVersion = true;
            return result;
        }
        if (arg == "--workspace")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --workspace requires a path or builtin:basic";
                return result;
            }
            result.config.workspaceSelector = argv[++i];
        }
        else if (arg == "--target")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --target requires editor, runtime, or server";
                return result;
            }
            SagaProductTargetKind parsed = SagaProductTargetKind::Editor;
            if (!ParseTargetKind(argv[++i], parsed))
            {
                result.ok = false;
                result.error = "Saga: unknown target '" + std::string(argv[i]) + "'";
                return result;
            }
            result.config.target = parsed;
        }
        else if (arg == "--version-info")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --version-info requires a path";
                return result;
            }
            result.config.versionInfoPath = argv[++i];
        }
        else if (arg == "--launcher-distribution-report")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error =
                    "Saga: --launcher-distribution-report requires a path";
                return result;
            }
            result.config.launcherDistributionReportPath = argv[++i];
        }
        else if (arg == "--package-manifest")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --package-manifest requires a path";
                return result;
            }
            result.config.packageManifestPath = std::filesystem::path(argv[++i]);
        }
        else if (arg == "--validate-sagascript")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --validate-sagascript requires a .sagaproj manifest";
                return result;
            }
            result.config.validateSagaScript = true;
            result.config.sagaScriptProjectManifest =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--workflow-smoke")
        {
            result.config.workflowSmoke = true;
        }
        else if (arg == "--play-smoke")
        {
            result.config.playSmoke = true;
        }
        else if (arg == "--play-report-out")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --play-report-out requires a path";
                return result;
            }
            result.config.playSmokeReportPath = std::filesystem::path(argv[++i]);
        }
        else if (arg == "--project")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --project requires a path";
                return result;
            }
            result.config.workflowProjectPath = std::filesystem::path(argv[++i]);
        }
        else if (arg == "--authoring-mode")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --authoring-mode requires a work mode id";
                return result;
            }
            result.config.authoringMode = argv[++i];
            explicitAuthoringMode = true;
            if (result.config.authoringMode == "level1")
                result.config.authoringMode = "quick-production";
            else if (result.config.authoringMode == "level2")
                result.config.authoringMode = "balanced";
            else if (result.config.authoringMode == "level3")
                result.config.authoringMode = "full-control";
            if (result.config.authoringMode != "quick-production" &&
                result.config.authoringMode != "balanced" &&
                result.config.authoringMode != "full-control")
            {
                result.ok = false;
                result.error = "Saga: unknown authoring mode '" +
                    result.config.authoringMode + "'";
                return result;
            }
        }
        else if (arg == "--profile")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --profile requires a profile id";
                return result;
            }
            result.config.workflowProfile = argv[++i];
            if (!explicitAuthoringMode)
            {
                const std::string& legacy = result.config.workflowProfile;
                if (legacy == "advanced" || legacy == "studio" ||
                    legacy == "pro" || legacy == "technical" ||
                    legacy.find("advanced") != std::string::npos ||
                    legacy.find("studio") != std::string::npos)
                    result.config.authoringMode = "full-control";
                else if (legacy == "basic" || legacy == "creator" ||
                         legacy == "beginner" ||
                         legacy.find("basic") != std::string::npos ||
                         legacy.find("beginner") != std::string::npos)
                    result.config.authoringMode = "quick-production";
                else
                    result.config.authoringMode = "balanced";
            }
        }
        else if (arg == "--workflow-report-out")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --workflow-report-out requires a path";
                return result;
            }
            result.config.workflowReportPath = std::filesystem::path(argv[++i]);
        }
        else if (arg == "--local-workspace-transaction-smoke")
        {
            result.config.localWorkspaceTransactionSmoke = true;
        }
        else if (arg == "--local-workspace-presence-lock-smoke")
        {
            result.config.localWorkspacePresenceLockSmoke = true;
        }
        else if (arg == "--local-workspace-review-smoke")
        {
            result.config.localWorkspaceReviewSmoke = true;
        }
        else if (arg == "--local-workspace-role-smoke")
        {
            result.config.localWorkspaceRoleSmoke = true;
        }
        else if (arg == "--local-workspace-slice-smoke")
        {
            result.config.localWorkspaceSliceSmoke = true;
        }
        else if (arg == "--local-workspace-approval-gate-smoke")
        {
            result.config.localWorkspaceApprovalGateSmoke = true;
        }
        else if (arg == "--actor")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --actor requires an id";
                return result;
            }
            result.config.localWorkspaceActorId = argv[++i];
        }
        else if (arg == "--operation")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --operation requires a kind";
                return result;
            }
            result.config.localWorkspaceOperationKind = argv[++i];
        }
        else if (arg == "--transaction-report-out")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error =
                    "Saga: --transaction-report-out requires a path";
                return result;
            }
            result.config.localWorkspaceTransactionReportPath =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--lock-target")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --lock-target requires a path";
                return result;
            }
            result.config.localWorkspaceLockTargetPath =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--presence-lock-report-out")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error =
                    "Saga: --presence-lock-report-out requires a path";
                return result;
            }
            result.config.localWorkspacePresenceLockReportPath =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--review-target")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --review-target requires a path";
                return result;
            }
            result.config.localWorkspaceReviewTargetPath =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--comment")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --comment requires text";
                return result;
            }
            result.config.localWorkspaceReviewComment = argv[++i];
        }
        else if (arg == "--review-report-out")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error =
                    "Saga: --review-report-out requires a path";
                return result;
            }
            result.config.localWorkspaceReviewReportPath =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--role")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --role requires a name";
                return result;
            }
            result.config.localWorkspaceRoleName = argv[++i];
        }
        else if (arg == "--permission")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --permission requires a name";
                return result;
            }
            result.config.localWorkspacePermissionName = argv[++i];
        }
        else if (arg == "--role-report-out")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error =
                    "Saga: --role-report-out requires a path";
                return result;
            }
            result.config.localWorkspaceRoleReportPath =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--slice")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --slice requires a name";
                return result;
            }
            result.config.localWorkspaceSliceName = argv[++i];
        }
        else if (arg == "--slice-target")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --slice-target requires a path";
                return result;
            }
            result.config.localWorkspaceSliceTargetPath =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--slice-report-out")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error =
                    "Saga: --slice-report-out requires a path";
                return result;
            }
            result.config.localWorkspaceSliceReportPath =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--gate-target")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --gate-target requires a path";
                return result;
            }
            result.config.localWorkspaceGateTargetPath =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--approval-state")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: --approval-state requires a state";
                return result;
            }
            result.config.localWorkspaceApprovalState = argv[++i];
        }
        else if (arg == "--approval-gate-report-out")
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error =
                    "Saga: --approval-gate-report-out requires a path";
                return result;
            }
            result.config.localWorkspaceApprovalGateReportPath =
                std::filesystem::path(argv[++i]);
        }
        else if (arg == "--prepare-only")
        {
            result.config.prepareOnly = true;
        }
        else if (IsQtOptionWithValue(arg))
        {
            if (!HasValue(i, argc))
            {
                result.ok = false;
                result.error = "Saga: " + arg + " requires a value";
                return result;
            }
            ++i;
        }
        else if (IsQtOptionWithInlineValue(arg))
        {
            continue;
        }
        else if (arg == "--stage-packages" || arg == "--package-profile" ||
                 arg == "--target-platform" || arg == "--runtime-compatibility" ||
                 arg == "--package-report" || arg == "--publish-check" ||
                 arg == "--publish-profile" || arg == "--publish-report" ||
                 arg == "--publish-diagnostics")
        {
            result.ok = false;
            result.error = "Saga: package workflows moved to 'sagapack stage' and "
                "'sagapack publish-check'";
            return result;
        }
        else if (!arg.empty() && arg[0] != '-' &&
                 std::filesystem::path(arg).extension() == ".sagaproj" &&
                 result.config.workflowProjectPath.empty())
        {
            result.config.workflowProjectPath = arg;
        }
        else
        {
            result.ok = false;
            result.error = "Saga: unknown argument '" + arg + "'";
            return result;
        }
    }

    return result;
}

const char* SagaBuildVersionString() noexcept
{
    return SAGA_VERSION_STRING;
}

SagaProductInfo MakeBuiltProductInfo()
{
    SagaProductInfo info;
    info.distributionVersion = SAGA_VERSION_BASE;
    info.buildVersion = SAGA_VERSION_STRING;
    info.gitCommit = SAGA_GIT_COMMIT;
    info.platform = SAGA_PRODUCT_PLATFORM;
    info.binaries = { "Saga" };
    return info;
}

SagaProductInfo LoadProductInfo(const SagaAppConfig& config,
                                std::string& outError)
{
    SagaProductInfo fallback = MakeBuiltProductInfo();
    outError.clear();

    if (config.versionInfoPath.empty() ||
        !std::filesystem::exists(config.versionInfoPath))
    {
        return fallback;
    }

    std::ifstream input(config.versionInfoPath);
    if (!input.is_open())
    {
        outError = "Cannot open product version info: " +
            config.versionInfoPath.string();
        return fallback;
    }

    nlohmann::json json;
    try
    {
        input >> json;
    }
    catch (const nlohmann::json::exception& e)
    {
        outError = std::string("Cannot parse product version info: ") + e.what();
        return fallback;
    }

    SagaProductInfo info;
    info.productName = ReadString(json, "productName", fallback.productName);
    info.distributionVersion =
        ReadString(json, "distributionVersion", fallback.distributionVersion);
    info.buildVersion = ReadString(json, "buildVersion", fallback.buildVersion);
    info.gitCommit = ReadString(json, "gitCommit", fallback.gitCommit);
    info.platform = ReadString(json, "platform", fallback.platform);
    info.binaries = ReadStringArray(json, "binaries");
    if (info.binaries.empty())
    {
        info.binaries = fallback.binaries;
    }
    return info;
}

} // namespace SagaProduct
