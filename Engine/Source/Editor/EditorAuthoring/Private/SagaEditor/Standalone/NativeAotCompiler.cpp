// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Standalone/NativeAotCompiler.h"

#include "SagaEditor/Processes/ToolProcessRunner.h"

#include "SagaEngine/Core/Platform/ErrorText.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace SagaEditor
{
namespace
{
namespace fs = std::filesystem;

/// Feature switches a published game is compiled with: no runtime code
/// generation, no debugger or stack trace support, invariant culture.
constexpr const char* FeatureSwitches[] = {
    "System.ComponentModel.DefaultValueAttribute.IsSupported=false",
    "System.ComponentModel.Design.IDesignerHost.IsSupported=false",
    "System.ComponentModel.TypeConverter.EnableUnsafeBinaryFormatterInDesigntimeLicenseContextSerialization=false",
    "System.ComponentModel.TypeDescriptor.IsComObjectDescriptorSupported=false",
    "System.Data.DataSet.XmlSerializationIsSupported=false",
    "System.Diagnostics.Debugger.IsSupported=false",
    "System.Diagnostics.StackTrace.IsSupported=false",
    "System.Diagnostics.Tracing.EventSource.IsSupported=false",
    "System.Globalization.Invariant=true",
    "System.Globalization.PredefinedCulturesOnly=true",
    "System.Linq.Expressions.CanEmitObjectArrayDelegate=false",
    "System.Net.SocketsHttpHandler.Http3Support=false",
    "System.Reflection.Metadata.MetadataUpdater.IsSupported=false",
    "System.Resources.ResourceManager.AllowCustomResourceTypes=false",
    "System.Resources.UseSystemResourceKeys=true",
    "System.Runtime.CompilerServices.RuntimeFeature.IsDynamicCodeSupported=false",
    "System.Runtime.InteropServices.BuiltInComInterop.IsSupported=false",
    "System.Runtime.InteropServices.EnableConsumingManagedCodeFromNativeHosting=false",
    "System.Runtime.InteropServices.EnableCppCLIHostActivation=false",
    "System.Runtime.InteropServices.Marshalling.EnableGeneratedComInterfaceComImportInterop=false",
    "System.Runtime.Serialization.EnableUnsafeBinaryFormatterSerialization=false",
    "System.StartupHookProvider.IsSupported=false",
    "System.Text.Encoding.EnableUnsafeUTF7Encoding=false",
    "System.Text.Json.JsonSerializer.IsReflectionEnabledByDefault=false",
    "System.Threading.Thread.EnableAutoreleasePool=false",
    "System.Threading.ThreadPool.UseWindowsThreadPool=true",
};

constexpr const char* RuntimeLibraries[] = {
    "dllmain.obj", "bootstrapperdll.obj", "Runtime.WorkstationGC.lib",
    "eventpipe-disabled.lib", "Runtime.VxsortDisabled.lib", "standalonegc-disabled.lib",
    "aotminipal.lib", "zlibstatic.lib", "brotlicommon.lib", "brotlienc.lib",
    "brotlidec.lib", "System.Globalization.Native.Aot.lib",
    "System.IO.Compression.Native.Aot.lib",
};

constexpr const char* SystemLibraries[] = {
    "advapi32.lib", "bcrypt.lib", "crypt32.lib", "iphlpapi.lib", "kernel32.lib",
    "mswsock.lib", "ncrypt.lib", "normaliz.lib", "ntdll.lib", "ole32.lib",
    "oleaut32.lib", "secur32.lib", "user32.lib", "version.lib", "ws2_32.lib",
};

std::string Environment(const char* name)
{
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{} : std::string(value);
}

/// Child folders sorted newest version first.
std::vector<fs::path> VersionsNewestFirst(const fs::path& directory)
{
    std::vector<fs::path> versions;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(directory, error))
        if (entry.is_directory(error)) versions.push_back(entry.path());
    std::sort(versions.begin(), versions.end(), [](const fs::path& left, const fs::path& right)
    {
        // Compare dotted versions number by number so 14.9 sorts below 14.38.
        auto parts = [](const std::string& text)
        {
            std::vector<long> numbers;
            std::size_t start = 0;
            while (start <= text.size())
            {
                const auto end = text.find('.', start);
                numbers.push_back(std::strtol(text.substr(start, end - start).c_str(), nullptr, 10));
                if (end == std::string::npos) break;
                start = end + 1;
            }
            return numbers;
        };
        return parts(left.filename().string()) > parts(right.filename().string());
    });
    return versions;
}

/// The newest MSVC toolset that has an x64 linker and its libraries, in any
/// Visual Studio or Build Tools installation.
bool FindMsvc(fs::path& linker, fs::path& libraries)
{
    std::error_code error;
    for (const char* variable : {"ProgramFiles(x86)", "ProgramFiles"})
    {
        const auto base = Environment(variable);
        if (base.empty()) continue;
        const fs::path studio = fs::path(base) / "Microsoft Visual Studio";
        for (const auto& version : VersionsNewestFirst(studio))
            for (const auto& edition : VersionsNewestFirst(version))
                for (const auto& toolset : VersionsNewestFirst(edition / "VC/Tools/MSVC"))
                {
                    const auto candidate = toolset / "bin/Hostx64/x64/link.exe";
                    if (fs::is_regular_file(candidate, error) &&
                        fs::is_directory(toolset / "lib/x64", error))
                    {
                        linker = candidate;
                        libraries = toolset / "lib/x64";
                        return true;
                    }
                }
    }
    return false;
}

/// The newest Windows SDK with the x64 system and universal CRT libraries.
bool FindWindowsSdk(fs::path& system, fs::path& crt)
{
    std::error_code error;
    const auto base = Environment("ProgramFiles(x86)");
    if (base.empty()) return false;
    for (const auto& version : VersionsNewestFirst(fs::path(base) / "Windows Kits/10/Lib"))
        if (fs::is_regular_file(version / "um/x64/kernel32.lib", error) &&
            fs::is_regular_file(version / "ucrt/x64/ucrt.lib", error))
        {
            system = version / "um/x64";
            crt = version / "ucrt/x64";
            return true;
        }
    return false;
}

bool WriteText(const fs::path& path, const std::string& text)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << text;
    return static_cast<bool>(output);
}

std::string Quoted(const fs::path& path) { return "\"" + path.string() + "\""; }

/// The scripts compiler names the assembly "<name>.Scripts" and its file
/// "<name>.scripts.dll"; NativeAOT roots assemblies by name.
std::string ScriptAssemblyName(const fs::path& scriptAssembly)
{
    auto name = scriptAssembly.stem().string();
    constexpr std::string_view suffix = ".scripts";
    if (name.size() > suffix.size() && name.ends_with(suffix))
        name.replace(name.size() - suffix.size(), suffix.size(), ".Scripts");
    return name;
}

std::string Tail(const ToolProcessResult& result)
{
    auto text = result.standardOutput + result.standardError;
    if (text.size() > 2000) text = text.substr(text.size() - 2000);
    return text.empty() ? result.diagnosticMessage : text;
}

} // namespace

const char* NativeGameCodeFileName() { return "GameCode.dll"; }

std::optional<NativeAotToolchain> FindNativeAotToolchain(
    const fs::path& productRoot, std::string& whyMissing, bool* needsCppTools)
{
    if (needsCppTools) *needsCppTools = false;
#if !defined(_WIN32) || !(defined(_M_X64) || defined(__x86_64__))
    (void)productRoot;
    whyMissing = "Compiling game code to machine code is available on Windows x64 only.";
    return std::nullopt;
#else
    std::error_code error;
    const auto root = productRoot / "toolchains/NativeAot";
    NativeAotToolchain toolchain{root / "ilc/ilc.exe", root / "framework", root / "native",
        root / "WindowsAPIs.txt", {}, {}};
    if (!fs::is_regular_file(toolchain.compiler, error) ||
        !fs::is_directory(toolchain.framework, error) ||
        !fs::is_regular_file(toolchain.native / "Runtime.WorkstationGC.lib", error) ||
        !fs::is_regular_file(toolchain.windowsApis, error))
    {
        whyMissing = "Saga's NativeAOT compiler is missing from " + root.string() + ".";
        return std::nullopt;
    }
    fs::path msvcLibraries, system, crt;
    if (!FindMsvc(toolchain.linker, msvcLibraries))
    {
        if (needsCppTools) *needsCppTools = true;
        whyMissing = "No Microsoft C++ linker was found. Install Visual Studio Build Tools "
                     "with the \"Desktop development with C++\" workload.";
        return std::nullopt;
    }
    if (!FindWindowsSdk(system, crt))
    {
        if (needsCppTools) *needsCppTools = true;
        whyMissing = "No Windows SDK libraries were found. Install the Windows SDK with "
                     "Visual Studio Build Tools.";
        return std::nullopt;
    }
    toolchain.libraryDirectories = {msvcLibraries, crt, system};
    return toolchain;
#endif
}

bool StartCppBuildToolsInstall(std::string& error)
{
#ifdef _WIN32
    // winget runs Microsoft's Visual Studio installer; --passive shows its
    // progress and the creator accepts Microsoft's license there.
    const wchar_t* arguments =
        L"install -e --id Microsoft.VisualStudio.BuildTools --source winget "
        L"--override \"--passive --wait --add Microsoft.VisualStudio.Workload.VCTools "
        L"--includeRecommended\"";
    const auto started = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", L"winget.exe", arguments, nullptr, SW_SHOWNORMAL));
    if (started > 32) return true;
    error = "Windows could not start winget. Install \"Visual Studio Build Tools\" with the "
            "\"Desktop development with C++\" workload from visualstudio.microsoft.com.";
    return false;
#else
    error = "C++ Build Tools are installed on Windows only.";
    return false;
#endif
}

NativeAotResult CompileNativeGameCode(const NativeAotRequest& request)
{
    NativeAotResult result;
    const auto& toolchain = request.toolchain;
    std::error_code error;
    fs::create_directories(request.workDirectory, error);
    fs::create_directories(request.outputLibrary.parent_path(), error);
    if (error)
    {
        result.message = "The native compiler's work folder could not be created: " +
            SagaEngine::Core::ErrorText(error);
        return result;
    }
    const auto object = request.workDirectory / "GameCode.obj";
    const auto exports = request.workDirectory / "GameCode.def";

    std::string compile = request.scriptAssembly.string() + "\n";
    compile += "-o:" + object.string() + "\n";
    compile += "-r:" + request.runtimeBridge.string() + "\n";
    for (const auto& entry : fs::directory_iterator(toolchain.framework, error))
        if (entry.path().extension() == ".dll") compile += "-r:" + entry.path().string() + "\n";
    for (const auto& entry : fs::directory_iterator(toolchain.native, error))
        if (entry.path().extension() == ".dll" &&
            entry.path().filename().string().starts_with("System.Private."))
            compile += "-r:" + entry.path().string() + "\n";
    compile +=
        "--targetos:win\n--targetarch:x64\n-O\n--nativelib\n"
        "--exportsfile:" + exports.string() + "\n"
        "--export-unmanaged-entrypoints\n"
        "--initassembly:System.Private.CoreLib\n"
        "--initassembly:System.Private.TypeLoader\n"
        "--initassembly:System.Private.Reflection.Execution\n"
        "--directpinvoke:System.Globalization.Native\n"
        "--directpinvoke:System.IO.Compression.Native\n"
        "--directpinvokelist:" + toolchain.windowsApis.string() + "\n"
        "--scanreflection\n--methodbodyfolding:all\n--resilient\n--singlewarn\n"
        "--nowarn:IL2104;IL2121;IL3053\n"
        "--root:" + ScriptAssemblyName(request.scriptAssembly) + "\n"
        "--root:SagaScript.RuntimeBridge\n"
        "--generateunmanagedentrypoints:SagaScript.RuntimeBridge\n"
        "--generateunmanagedentrypoints:System.Private.CoreLib,HIDDEN\n";
    for (const char* feature : FeatureSwitches)
        compile += std::string("--feature:") + feature + "\n--runtimeknob:" + feature + "\n";
    const auto compileResponse = request.workDirectory / "compile.rsp";
    if (!WriteText(compileResponse, compile))
    {
        result.message = "The native compiler's response file could not be written.";
        return result;
    }

    ToolProcessRunner runner;
    ToolProcessRequest process;
    process.workingDirectory = request.workDirectory;
    process.timeout = std::chrono::minutes(10);
    process.outputLimitBytes = 4 * 1024 * 1024;
    process.cancellationRequested = request.cancellationRequested;
    process.executable = toolchain.compiler;
    process.arguments = {"@" + compileResponse.string()};
    const auto compiled = runner.Run(process);
    if (!compiled.Succeeded())
    {
        result.cancelled = compiled.classification == ToolProcessExitClassification::Cancelled;
        result.message = "Compiling the game code to machine code failed: " + Tail(compiled);
        return result;
    }

    std::string link = Quoted(object) + "\n/OUT:" + Quoted(request.outputLibrary) +
        "\n/DEF:" + Quoted(exports) +
        // The import library and export file are build leftovers, not game files.
        "\n/IMPLIB:" + Quoted(request.workDirectory / "GameCode.lib") + "\n";
    for (const auto& directory : toolchain.libraryDirectories)
        link += "/LIBPATH:" + Quoted(directory) + "\n";
    link += "/DLL\n";
    for (const char* library : RuntimeLibraries) link += Quoted(toolchain.native / library) + "\n";
    for (const char* library : SystemLibraries) link += std::string(library) + "\n";
    link += "/NOLOGO\n/MANIFEST:NO\n/MERGE:.managedcode=.text\n/MERGE:hydrated=.bss\n"
            "/INCREMENTAL:NO\n/IGNORE:4104\n/CETCOMPAT\n/NODEFAULTLIB:libucrt.lib\n"
            "/DEFAULTLIB:ucrt.lib\n/OPT:REF\n/OPT:ICF\n/RELEASE\n";
    const auto linkResponse = request.workDirectory / "link.rsp";
    if (!WriteText(linkResponse, link))
    {
        result.message = "The linker's response file could not be written.";
        return result;
    }
    process.executable = toolchain.linker;
    process.arguments = {"@" + linkResponse.string()};
    const auto linked = runner.Run(process);
    if (!linked.Succeeded() || !fs::is_regular_file(request.outputLibrary, error))
    {
        result.cancelled = linked.classification == ToolProcessExitClassification::Cancelled;
        result.message = "Linking the game code failed: " + Tail(linked);
        return result;
    }
    result.succeeded = true;
    return result;
}

} // namespace SagaEditor
