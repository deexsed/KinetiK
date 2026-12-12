#pragma once

#include <kinetik/core/uuid.hpp>

#include <QUuid>

#include <cstring>

namespace kinetik::studio {

[[nodiscard]] inline core::Uuid newUuid()
{
    const auto bytes = QUuid::createUuid().toRfc4122();
    core::Uuid id;
    std::memcpy(id.data(), bytes.constData(), id.size());
    return id;
}

} // namespace kinetik::studio
