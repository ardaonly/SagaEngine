// SPDX-License-Identifier: MPL-2.0
/// @file CSharpOutline.h
/// @brief The types, fields, properties and methods a C# file declares,
///        with their lines, for the Code Box's Symbols list. It reads the
///        text as written, so it works before the language service is ready
///        and while the code does not compile.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

enum class CSharpSymbolKind
{
    Type,     ///< class, struct, interface, enum or record.
    Field,
    Property,
    Method,   ///< Methods and constructors.
};

struct CSharpSymbol
{
    CSharpSymbolKind kind = CSharpSymbolKind::Field;
    std::string name;    ///< "OpeningDoor", "closed", "OnUpdate".
    std::string label;   ///< As the list shows it: a method with its parameter types, "OnUpdate(float)".
    std::uint32_t line = 0; ///< Counted from 1.
    std::uint32_t depth = 0; ///< 0 for a type in the file, 1 for its members, and so on.
};

/// The file's symbols in the order they are written. Local variables and
/// anything inside a method body are left out.
[[nodiscard]] std::vector<CSharpSymbol> ReadCSharpOutline(std::string_view source);

} // namespace SagaEditor
