// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <PhosphorConfig/Schema.h>

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <expected>

namespace PhosphorControl {
class Notice;
}

namespace Lambent::ControlModule {

/// One settings file of Lambent, and the changes of the user that are not in the file yet.
///
/// The object that reads and writes the file is the one of the shell, so the file has the same rules here and there. A
/// second object of the same type, with no file, holds the draft. It refuses a value as the shell does. The running
/// shell follows the file, so nothing else needs to know about a save.
class StagedFile : public QObject
{
    Q_OBJECT

public:
    explicit StagedFile(QObject* parent = nullptr);
    ~StagedFile() override;

    /// The type, the default, the range and the choices of a key. Null for a key that no page shows.
    [[nodiscard]] const PhosphorConfig::KeyDef* keyDef(const QString& key) const;
    [[nodiscard]] QStringList keys() const;

    /// The value in the draft. It is invalid for a number that has no value.
    [[nodiscard]] QVariant value(const QString& key) const;
    [[nodiscard]] bool isModified(const QString& key) const;
    /// A value that the file cannot hold changes nothing.
    void setValue(const QString& key, const QVariant& value);
    void discard(const QStringList& keys);
    void reset(const QStringList& keys);
    /// Writes each change. A failure writes nothing and keeps the draft. The error is a text for the user.
    [[nodiscard]] std::expected<void, QString> save();

    /// The message about a mistake in the file.
    [[nodiscard]] virtual PhosphorControl::Notice* notice() const = 0;

Q_SIGNALS:
    void valueChanged(const QString& key);
    /// The file has other values, so isModified() can have another answer.
    void baselineChanged();

protected:
    struct Value
    {
        QString key;
        QVariant value;
    };
    /// The values of one step. The file gets them together, so it can take two times that change places.
    using Edit = QList<Value>;

    /// Call it at the end of the constructor.
    void init(QList<PhosphorConfig::KeyDef> keys);
    /// The file has other values. The changes of the user stay on top of them.
    void takeSaved();

    /// The values of the file.
    [[nodiscard]] virtual QVariantMap saved() const = 0;
    [[nodiscard]] virtual QVariantMap draft() const = 0;
    /// Makes the draft hold what the file has.
    virtual void resetDraft() = 0;
    /// Changes values in the draft, and the ones that belong to them. False when the shell refuses them.
    virtual bool edit(const Edit& values) = 0;
    /// Writes what the draft has and the file does not. @p edited has the keys that the user changed.
    [[nodiscard]] virtual std::expected<void, QString> write(const QStringList& edited) = 0;

private:
    void editAndNote(const Edit& values);
    /// Makes the draft from the file and the edits. An edit that does not fit any more goes.
    void rebuildDraft();
    /// Without a difference to the file, no edit is left.
    void forgetEditsWhenClean();
    /// Tells each value that is not the one from before.
    void announce();

    QHash<QString, PhosphorConfig::KeyDef> m_keys;
    /// saved() at the last look.
    QVariantMap m_base;
    /// The edits of the user since the last save, in their order. An edit can change more than its own value, and what
    /// it changes depends on the other values. So a new version of the file gets the same edits again, not their
    /// result.
    QList<Edit> m_edits;
    /// draft() at the last look.
    QVariantMap m_shown;
};

} // namespace Lambent::ControlModule
