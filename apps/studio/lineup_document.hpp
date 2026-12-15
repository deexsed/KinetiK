#pragma once

#include "studio_document.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QVariantMap>

#include <cstddef>
#include <string>

// A modal editor owns one GUI-thread draft. The scene stays read-only and
// provides candidates for vehicle assignments, never mutable entity handles.
class LineupDocument : public QObject {
    Q_OBJECT
    Q_PROPERTY(QUrl url READ url NOTIFY changed)
    Q_PROPERTY(QString fileName READ fileName NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool canSave READ canSave NOTIFY changed)
    Q_PROPERTY(int nameBytes READ nameBytes NOTIFY changed)
    Q_PROPERTY(bool canAdd READ canAdd NOTIFY changed)
    Q_PROPERTY(bool dirty READ dirty NOTIFY changed)
    Q_PROPERTY(int row READ row WRITE select NOTIFY changed)
    Q_PROPERTY(QStringList names READ names NOTIFY changed)
    Q_PROPERTY(QVariantMap current READ current NOTIFY changed)
    Q_PROPERTY(QString role READ role NOTIFY changed)
    Q_PROPERTY(QStringList bodies READ bodies NOTIFY changed)

public:
    explicit LineupDocument(QObject* parent = nullptr);
    [[nodiscard]] QUrl url() const { return url_; }
    [[nodiscard]] QString fileName() const { return url_.fileName(); }
    [[nodiscard]] QString message() const { return message_.isEmpty() ? validationError_ : message_; }
    [[nodiscard]] bool assigned() const { return assignmentError().isEmpty(); }
    [[nodiscard]] bool canSave() const { return !validated_.empty(); }
    [[nodiscard]] bool canAdd() const { return vehicles_.size() < bodies_.size() && assigned(); }
    [[nodiscard]] int nameBytes() const;
    [[nodiscard]] bool dirty() const { return dirty_; }
    [[nodiscard]] int row() const { return row_; }
    [[nodiscard]] QStringList names() const;
    [[nodiscard]] QVariantMap current() const { return vehicles_.at(row_).toObject().toVariantMap(); }
    [[nodiscard]] QString role() const;
    [[nodiscard]] QStringList bodies() const { return bodies_; }

    void select(int row);
    Q_INVOKABLE void reset(StudioDocument* scene);
    Q_INVOKABLE void add();
    Q_INVOKABLE void remove();
    Q_INVOKABLE void setField(const QString& path, const QVariant& value);
    // On failure retain the current draft, selection and previously saved file.
    Q_INVOKABLE bool open(const QUrl& file);
    Q_INVOKABLE bool save(const QUrl& file);

signals:
    void changed();

private:
    void edited();
    void validateDraft();
    QString assignmentError() const;
    QString nextBody() const;

    QUrl url_;
    QString message_;
    QString validationError_;
    std::string validated_;
    QStringList bodies_;
    std::size_t movingBodies_{};
    QJsonArray vehicles_;
    int row_{};
    bool dirty_{};
};
