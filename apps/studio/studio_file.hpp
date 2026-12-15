#pragma once

#include <QSaveFile>
#include <QUrl>

#include <stdexcept>
#include <string_view>

namespace kinetik::studio {

inline QString localFile(const QUrl& url)
{
    const auto file = url.toLocalFile();
    if (!url.isLocalFile() || file.isEmpty() || file.contains(QChar::Null) || url.hasQuery() || url.hasFragment()) {
        throw std::runtime_error{"Choose a local file"};
    }
    return file;
}

inline void publishFile(const QString& path, std::string_view bytes)
{
    QSaveFile output{path};
    const auto size = static_cast<qint64>(bytes.size());
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes.data(), size) != size || !output.commit()) {
        throw std::runtime_error{output.errorString().toUtf8().toStdString()};
    }
}

} // namespace kinetik::studio
