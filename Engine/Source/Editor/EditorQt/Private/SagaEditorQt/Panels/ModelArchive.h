// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Kit/SagaAssets.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{
struct ArchivedModel
{
    QString path;
    int ordinal = 0;
    std::size_t size = 0;
};

// Keep the exact bytes that produced the list until the user chooses or cancels.
struct ModelArchive
{
    QByteArray bytes;
    std::vector<ArchivedModel> models;
    bool rar = false;
};

struct ModelImportResult
{
    std::optional<KitItem> part;
    std::shared_ptr<const ModelArchive> choices;
    std::string problem;
    std::vector<std::string> omissions;
};

bool IsModelArchive(const QString& file);
QStringList ModelImportFilters();

/// Worker functions. Only a multi-model archive needs a second call.
ModelImportResult PrepareModelImport(const QString& file, const ModelSurfaceProgress& progress = {});
ModelImportResult ReadArchivedModel(const ModelArchive& archive, int index, const ModelSurfaceProgress& progress = {});
} // namespace SagaEditor
