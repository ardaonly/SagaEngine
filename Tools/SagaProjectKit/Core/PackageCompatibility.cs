// SPDX-License-Identifier: MPL-2.0

namespace SagaProjectKit.Core;

public static class PackageCompatibility
{
    // Only a breaking change in the package/managed API requires a new contract.
    // Keep the bridge assembly version and package descriptors in sync with it.
    public const string RuntimeVersion = "0.0.11";
    public const int LockSchemaVersion = 2;
}
