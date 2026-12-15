#include "lineup_document.hpp"
#include "studio_file.hpp"

#include <kinetik/core/file.hpp>
#include <kinetik/game/lineup.hpp>
#include <kinetik/network/protocol.hpp>

#include <QFileInfo>
#include <QJsonDocument>

#include <algorithm>
#include <filesystem>
#include <stdexcept>

namespace {

QJsonArray vehiclesFrom(const std::string& document)
{
    return QJsonDocument::fromJson(QByteArray::fromStdString(document)).object()["vehicles"].toArray();
}

QString lineupPath(const QUrl& file)
{
    const auto path = kinetik::studio::localFile(file);
    const QFileInfo info{path};
    if (!info.isAbsolute() || !path.endsWith(".lineup.json", Qt::CaseInsensitive) ||
        info.isSymLink() || (info.exists() && !info.isFile())) {
        throw std::invalid_argument{"Choose a regular .lineup.json file"};
    }
    return path;
}

} // namespace

LineupDocument::LineupDocument(QObject* parent) : QObject{parent}
{
    reset(nullptr);
}

QStringList LineupDocument::names() const
{
    QStringList list;
    for (const auto entry : vehicles_) list.append(entry.toObject()["name"].toString());
    return list;
}

int LineupDocument::nameBytes() const
{
    return static_cast<int>(vehicles_.at(row_).toObject()["name"].toString().toUtf8().size());
}

QString LineupDocument::role() const
{
    const auto vehicle = vehicles_.at(row_).toObject();
    kinetik::game::VehicleProfile profile{};
    profile.tuning.maxSpeed = static_cast<float>(vehicle["speed"].toInt());
    if (vehicle["weapon"].toObject()["kind"] == "guard") profile.weapon.kind = kinetik::game::WeaponKind::guard;
    const auto role = profile.role();
    return QString::fromLatin1(role.data(), static_cast<qsizetype>(role.size()));
}

void LineupDocument::reset(StudioDocument* scene)
{
    bodies_.clear();
    movingBodies_ = 0;
    if (scene) {
        const auto& world = scene->displayWorld();
        world.forEach([&](const auto& entity, const auto& id) {
            const auto body = world.rigidBody(entity).value();
            if (!body || body->motion == kinetik::world::MotionType::staticBody) return;
            // Snapshot capacity is shared with unassigned and kinematic scene bodies.
            ++movingBodies_;
            if (body->motion == kinetik::world::MotionType::dynamic && !world.parent(entity).value()) {
                bodies_.append(QString::fromStdString(kinetik::core::uuidString(id)));
            }
        });
        bodies_.sort();
    }
    vehicles_ = vehiclesFrom(kinetik::game::defaultLineup());
    for (qsizetype i = 0; i < vehicles_.size(); ++i) {
        auto entry = vehicles_.at(i).toObject();
        entry["entity"] = bodies_.value(i);
        vehicles_.replace(i, entry);
    }
    url_.clear();
    row_ = 0;
    dirty_ = false;
    validateDraft();
}

QString LineupDocument::assignmentError() const
{
    if (movingBodies_ > kinetik::network::maxActors) {
        return tr("This scene has %1 dynamic and kinematic bodies. Reduce the total to %2 before saving the lineup.")
            .arg(movingBodies_).arg(kinetik::network::maxActors);
    }
    if (bodies_.size() < 2) {
        return tr("Found %1 eligible bodies. Add at least two root-level dynamic rigid bodies to the scene.")
            .arg(bodies_.size());
    }
    if (vehicles_.size() > bodies_.size()) {
        return tr("Only %1 bodies are available. Remove extra vehicles or open the matching scene.").arg(bodies_.size());
    }
    QStringList used;
    for (qsizetype row = 0; row < vehicles_.size(); ++row) {
        const auto id = vehicles_.at(row).toObject()["entity"].toString();
        if (!bodies_.contains(id)) return tr("Choose a body from this scene for vehicle %1.").arg(row + 1);
        if (used.contains(id)) return tr("Vehicle %1 shares a body with another vehicle. Choose a different body.").arg(row + 1);
        used.append(id);
    }
    return {};
}

void LineupDocument::select(int row)
{
    if (row < 0 || row >= vehicles_.size() || row == row_) return;
    row_ = row;
    emit changed();
}

void LineupDocument::edited()
{
    dirty_ = true;
    validateDraft();
}

void LineupDocument::validateDraft()
{
    // The same normalized bytes that enable Save are published atomically.
    // In particular, the Game name limit is in UTF-8 bytes, not QString units.
    message_.clear();
    validated_.clear();
    validationError_ = assignmentError();
    if (validationError_.isEmpty()) {
        try {
            const QJsonDocument doc{QJsonObject{{"version", 1}, {"vehicles", vehicles_}}};
            validated_ = kinetik::game::normalizeLineup(doc.toJson(QJsonDocument::Compact).toStdString());
        } catch (const std::invalid_argument& error) {
            validationError_ = QString::fromUtf8(error.what());
        }
    }
    emit changed();
}

QString LineupDocument::nextBody() const
{
    for (const auto& body : bodies_) {
        if (std::ranges::none_of(vehicles_, [&](const QJsonValue& entry) { return entry.toObject()["entity"] == body; })) {
            return body;
        }
    }
    return {};
}

void LineupDocument::add()
{
    if (!canAdd()) return;
    auto entry = vehicles_.at(row_).toObject();
    entry["entity"] = nextBody();
    entry["name"] = tr("Vehicle %1").arg(vehicles_.size() + 1);
    row_ = static_cast<int>(vehicles_.size());
    vehicles_.append(entry);
    edited();
}

void LineupDocument::remove()
{
    if (vehicles_.size() <= 2) return;
    vehicles_.removeAt(row_);
    row_ = std::min(row_, static_cast<int>(vehicles_.size() - 1));
    edited();
}

void LineupDocument::setField(const QString& path, const QVariant& value)
{
    auto vehicle = vehicles_.at(row_).toObject();
    const auto group = path.section('.', 0, 0);
    const auto key = path.section('.', -1);
    auto fields = key == path ? vehicle : vehicle[group].toObject();
    const auto next = QJsonValue::fromVariant(value);
    if (!fields.contains(key) || fields[key].type() != next.type() || fields[key] == next) return;
    fields[key] = next;
    if (path == "equipment.operation") {
        fields["value"] = std::clamp(fields["value"].toInt(), next == "add" ? -99 : 1, next == "multiply" ? 200 : 100);
    }
    if (key == path) vehicle = fields;
    else vehicle[group] = fields;
    vehicles_.replace(row_, vehicle);
    edited();
}

bool LineupDocument::open(const QUrl& file)
{
    try {
        const auto bytes = kinetik::core::readBoundedFile(
            std::filesystem::path{lineupPath(file).toStdWString()}, 1, kinetik::game::maxLineupBytes);
        if (!bytes) throw std::invalid_argument{"Cannot read lineup. Choose a nonempty file up to 64 KiB."};
        vehicles_ = vehiclesFrom(kinetik::game::normalizeLineup(
            {reinterpret_cast<const char*>(bytes->data()), bytes->size()}));
    } catch (const std::exception& error) {
        message_ = QString::fromUtf8(error.what());
        emit changed();
        return false;
    }
    row_ = 0;
    dirty_ = false;
    url_ = file;
    validateDraft();
    return true;
}

bool LineupDocument::save(const QUrl& file)
{
    if (!canSave()) {
        message_.clear();
        emit changed();
        return false;
    }
    try {
        kinetik::studio::publishFile(lineupPath(file), validated_);
    } catch (const std::exception& error) {
        message_ = QString::fromUtf8(error.what());
        emit changed();
        return false;
    }
    dirty_ = false;
    url_ = file;
    message_.clear();
    emit changed();
    return true;
}
