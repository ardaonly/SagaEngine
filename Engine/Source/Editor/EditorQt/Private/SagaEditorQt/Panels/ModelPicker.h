// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "ModelArchive.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QVBoxLayout>

namespace SagaEditor
{
class ModelPicker final : public QDialog
{
public:
    ModelPicker(const ModelArchive& input, QWidget* parent) : QDialog(parent)
    {
        setObjectName(QStringLiteral("SagaArchivePicker"));
        setWindowTitle(tr("Import a 3D model"));
        setAttribute(Qt::WA_DeleteOnClose);
        resize(520, 380);
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(new QLabel(tr("Choose a model from the archive to place in the scene."), this));
        auto* search = new QLineEdit(this);
        search->setObjectName(QStringLiteral("SagaArchiveSearch"));
        search->setPlaceholderText(tr("Search by file or folder name"));
        search->setClearButtonEnabled(true);
        layout->addWidget(search);
        list->setObjectName(QStringLiteral("SagaArchiveModels"));
        list->setTextElideMode(Qt::ElideMiddle);
        list->setUniformItemSizes(true);
        for (const auto& model : input.models)
        {
            auto* item = new QListWidgetItem(model.path, list);
            item->setToolTip(QStringLiteral("<qt>%1</qt>").arg(model.path.toHtmlEscaped()));
            item->setData(Qt::UserRole, QLocale().formattedDataSize(static_cast<qint64>(model.size)));
        }
        layout->addWidget(list);
        auto* info = new QLabel(this);
        layout->addWidget(info);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        auto* apply = buttons->button(QDialogButtonBox::Ok);
        apply->setText(tr("Import"));
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(list, &QListWidget::itemActivated, this, &QDialog::accept);
        connect(list, &QListWidget::currentItemChanged, this, [info, apply](QListWidgetItem* item)
        {
            apply->setEnabled(item != nullptr);
            info->setText(item ? tr("%1 uncompressed").arg(item->data(Qt::UserRole).toString()) :
                                 tr("No matching models."));
        });
        connect(search, &QLineEdit::textChanged, this, [this](const QString& query)
        {
            int first = -1;
            for (int i = 0; i < list->count(); ++i)
            {
                auto* item = list->item(i);
                const bool match = item->text().contains(query, Qt::CaseInsensitive);
                item->setHidden(!match);
                if (match && first < 0) first = i;
            }
            list->setCurrentRow(first);
        });
        list->setCurrentRow(0);
        search->setFocus();
    }

    int SelectedIndex() const { return list->currentRow(); }

private:
    QListWidget* list = new QListWidget(this);
};
} // namespace SagaEditor
