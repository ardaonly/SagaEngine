# SPDX-License-Identifier: MPL-2.0
# Keep the bytes in one translation unit. Short rows also work with MSVC.
file(READ "${INPUT}" hex HEX)
if(NOT hex MATCHES "^4d5a")
    message(FATAL_ERROR "Expected a Windows game launcher in ${INPUT}")
endif()
string(REPEAT "." 32 row)
string(REGEX REPLACE "(${row})" "\\1\n" rows "${hex}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${rows}")
file(WRITE "${OUTPUT}" "#include <string_view>
namespace SagaEditor {
std::string_view WindowsGameLauncher() noexcept
{
    static const unsigned char data[] = {
${bytes}
    };
    return {reinterpret_cast<const char*>(data), sizeof(data)};
}
}
")
