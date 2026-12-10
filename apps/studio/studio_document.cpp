#include "studio_document.hpp"

#include <kinetik/serialization/scene.hpp>

#include <QSaveFile>
#include <QUuid>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {

using kinetik::core::Uuid;

Uuid newUuid()
{
    const auto bytes = QUuid::createUuid().toRfc4122();
    Uuid id;
    std::memcpy(id.data(), bytes.constData(), id.size());
    return id;
}

QString uuidText(const Uuid& id)
{
    return QString::fromStdString(kinetik::core::uuidString(id));
}

Uuid parseId(const QString& value)
{
    return kinetik::core::parseUuid(value.toLatin1().toStdString());
}

QString localFile(const QUrl& url)
{
    const auto file = url.toLocalFile();
    if (!url.isLocalFile() || file.isEmpty()) {
        throw std::runtime_error{"Choose a local scene file"};
    }
    return file;
}

float coordinate(double value)
{
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max()) {
        throw std::runtime_error{"Position must contain finite coordinates representable in metres"};
    }
    return static_cast<float>(value);
}

using Vector = std::array<double, 3>;

Vector cross(const Vector& a, const Vector& b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

double dot(const Vector& a, const Vector& b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

struct ParentBasis {
    std::array<Vector, 3> inverseRows{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    Vector columnScales{1, 1, 1};
};

std::optional<ParentBasis> inverseParentBasis(const kinetik::world::World& world, const Uuid& id)
{
    const auto entity = world.find(id);
    if (!entity) {
        return std::nullopt;
    }
    const auto parent = world.parent(*entity);
    if (!parent) {
        return std::nullopt;
    }
    ParentBasis basis;
    if (!*parent) {
        return basis;
    }
    const auto matrix = world.worldMatrix(**parent);
    if (!matrix) {
        return std::nullopt;
    }

    // Equilibrate columns first. Nonuniform scale alone should not make a
    // rotated basis appear singular, nor overflow the cofactor products.
    std::array<Vector, 3> columns;
    for (std::size_t axis = 0; axis < columns.size(); ++axis) {
        auto& column = columns[axis];
        column = {(*matrix)[4 * axis], (*matrix)[4 * axis + 1], (*matrix)[4 * axis + 2]};
        const auto scale = std::max({std::abs(column[0]), std::abs(column[1]), std::abs(column[2])});
        if (scale == 0.0) {
            return std::nullopt;
        }
        basis.columnScales[axis] = scale;
        for (auto& component : column) {
            component /= scale;
        }
    }
    const auto& [x, y, z] = columns;
    basis.inverseRows = {cross(y, z), cross(z, x), cross(x, y)};
    const auto determinant = dot(x, basis.inverseRows[0]);
    // Near-collinear equilibrated columns do not define a stable inverse.
    if (std::abs(determinant) <= 64.0 * std::numeric_limits<double>::epsilon()) {
        return std::nullopt;
    }
    for (auto& row : basis.inverseRows) {
        for (auto& component : row) {
            component /= determinant;
        }
    }
    return basis;
}

} // namespace

StudioDocument::StudioDocument(QObject* parent)
    : QAbstractListModel{parent}, document_{std::make_unique<SceneDocument>(newUuid())}
{}

int StudioDocument::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant StudioDocument::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || !checkIndex(index, CheckIndexOption::IndexIsValid | CheckIndexOption::ParentIsInvalid)) {
        return {};
    }
    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    switch (role) {
    case EntityId: return row.id;
    case DisplayName:
    case Qt::DisplayRole: return row.name;
    case Depth: return row.depth;
    default: return {};
    }
}

QHash<int, QByteArray> StudioDocument::roleNames() const
{
    return {{EntityId, "entityId"}, {DisplayName, "displayName"}, {Depth, "depth"}};
}

QString StudioDocument::selectedId() const
{
    return selected_ ? uuidText(*selected_) : QString{};
}

void StudioDocument::setSelectedId(const QString& value)
{
    attempt([&] {
        const auto id = value.isEmpty() ? std::nullopt : std::optional{parseId(value)};
        if (id && !document_->world().find(*id)) {
            throw std::runtime_error{"Entity is absent from the current scene"};
        }
        if (selected_ != id) {
            selected_ = id;
            emit selectionChanged();
        }
    });
}

std::optional<StudioDocument::LocalTransform> StudioDocument::selectedTransform() const
{
    if (selected_) {
        const auto& world = document_->world();
        if (const auto handle = world.find(*selected_)) {
            return world.localTransform(*handle).value_or(std::nullopt);
        }
    }
    return std::nullopt;
}

bool StudioDocument::hasSelectedTransform() const
{
    return selectedTransform().has_value();
}

QString StudioDocument::selectedParentId() const
{
    if (selected_) {
        const auto& world = document_->world();
        if (const auto handle = world.find(*selected_)) {
            if (const auto parent = world.parent(*handle).value_or(std::nullopt)) {
                return uuidText(world.uuid(*parent).value());
            }
        }
    }
    return {};
}

QVector3D StudioDocument::selectedPosition() const
{
    const auto local = selectedTransform();
    return local ? QVector3D{local->position[0], local->position[1], local->position[2]} : QVector3D{};
}

std::optional<QVector3D> StudioDocument::selectedWorldPosition() const
{
    if (!selected_) {
        return std::nullopt;
    }
    const auto& world = document_->world();
    const auto entity = world.find(*selected_);
    if (!entity) {
        return std::nullopt;
    }
    const auto matrix = world.worldMatrix(*entity);
    if (!matrix) {
        return std::nullopt;
    }
    constexpr auto limit = std::numeric_limits<float>::max();
    if (std::abs((*matrix)[12]) > limit || std::abs((*matrix)[13]) > limit || std::abs((*matrix)[14]) > limit) {
        return std::nullopt;
    }
    return QVector3D{static_cast<float>((*matrix)[12]), static_cast<float>((*matrix)[13]),
                     static_cast<float>((*matrix)[14])};
}

bool StudioDocument::canTranslateSelection() const
{
    return selected_ && selectedTransform() && inverseParentBasis(document_->world(), *selected_);
}

bool StudioDocument::translateSelectedWorld(const QString& expectedId, const QVector3D& worldDelta)
{
    return attempt([&] {
        if (!selected_ || expectedId != selectedId()) {
            throw std::runtime_error{"Selection changed during the move"};
        }
        auto local = selectedTransform();
        if (!local) {
            throw std::runtime_error{"Select an entity with a transform"};
        }
        const auto basis = inverseParentBasis(document_->world(), *selected_);
        if (!basis) {
            throw std::runtime_error{"The parent transform cannot be inverted for a world-space move"};
        }
        const Vector delta{worldDelta.x(), worldDelta.y(), worldDelta.z()};
        for (std::size_t axis = 0; axis < local->position.size(); ++axis) {
            const auto displacement = dot(basis->inverseRows[axis], delta) / basis->columnScales[axis];
            local->position[axis] = coordinate(local->position[axis] + displacement);
        }
        applySelectedTransform(*local);
    });
}

template <class Operation>
bool StudioDocument::attempt(Operation&& operation)
{
    try {
        operation();
        setError({});
        return true;
    } catch (const std::exception& error) {
        setError(QString::fromUtf8(error.what()));
        return false;
    }
}

bool StudioDocument::newScene()
{
    return attempt([&] { replaceDocument(std::make_unique<SceneDocument>(newUuid()), {}); });
}

bool StudioDocument::openScene(const QUrl& file)
{
    return attempt([&] {
        auto loaded = kinetik::serialization::loadScene(std::filesystem::path{localFile(file).toStdWString()});
        replaceDocument(std::make_unique<SceneDocument>(std::move(loaded)), file);
    });
}

bool StudioDocument::saveScene(const QUrl& file)
{
    return attempt([&] {
        QSaveFile output{localFile(file)};
        std::ostringstream stream;
        kinetik::serialization::saveScene(stream, document_->id(), document_->world());
        const auto data = stream.view();
        const auto size = static_cast<qint64>(data.size());
        if (!output.open(QIODevice::WriteOnly) || output.write(data.data(), size) != size || !output.commit()) {
            throw std::runtime_error{output.errorString().toUtf8().toStdString()};
        }
        url_ = file;
        document_->markSaved();
        emit documentStateChanged();
    });
}

bool StudioDocument::createEntity(bool asChild)
{
    return attempt([&] {
        if (asChild && !selected_) {
            throw std::runtime_error{"Select a parent for the new entity"};
        }
        const auto id = newUuid();
        if (document_->create(id, asChild ? selected_ : std::nullopt)) {
            selected_ = id;
            publishEdit(true);
        }
    });
}

bool StudioDocument::deleteSelected()
{
    return attempt([&] {
        if (selected_ && document_->erase(*selected_)) {
            selected_.reset();
            publishEdit(true);
        }
    });
}

bool StudioDocument::setSelectedPosition(double x, double y, double z)
{
    return attempt([&] {
        auto local = selectedTransform();
        if (!local) {
            throw std::runtime_error{"Select an entity with a transform"};
        }
        local->position = {coordinate(x), coordinate(y), coordinate(z)};
        applySelectedTransform(*local);
    });
}

void StudioDocument::applySelectedTransform(const LocalTransform& local)
{
    if (document_->setLocalTransform(*selected_, local)) {
        publishEdit(false);
    }
}

bool StudioDocument::reparentSelected(const QString& parentId)
{
    return attempt([&] {
        if (selected_ && document_->reparent(*selected_, parentId.isEmpty() ? std::nullopt : std::optional{parseId(parentId)})) {
            publishEdit(true);
        }
    });
}

bool StudioDocument::undo()
{
    return attempt([&] { if (document_->undo()) { publishEdit(true); } });
}

bool StudioDocument::redo()
{
    return attempt([&] { if (document_->redo()) { publishEdit(true); } });
}

void StudioDocument::rebuildHierarchy()
{
    const auto& world = document_->world();
    std::map<std::optional<Uuid>, std::vector<Uuid>> children;
    world.forEach([&](const auto& entity, const auto& id) {
        const auto parent = world.parent(entity).value_or(std::nullopt);
        children[parent ? std::optional{world.uuid(*parent).value()} : std::nullopt].push_back(id);
    });
    std::vector<std::pair<Uuid, int>> pending;
    const auto queueChildren = [&](const std::optional<Uuid>& parent, int depth) {
        if (const auto group = children.find(parent); group != children.end()) {
            auto& ids = group->second;
            std::ranges::sort(ids);
            for (auto id = ids.rbegin(); id != ids.rend(); ++id) {
                pending.emplace_back(*id, depth);
            }
        }
    };
    queueChildren(std::nullopt, 0);
    std::vector<Row> rows;
    while (!pending.empty()) {
        const auto [id, depth] = pending.back();
        pending.pop_back();
        const auto fullId = uuidText(id);
        rows.push_back({fullId, tr("Entity %1").arg(fullId.left(8)), depth});
        queueChildren(id, depth + 1);
    }
    beginResetModel();
    rows_ = std::move(rows);
    endResetModel();
}

void StudioDocument::publishEdit(bool hierarchyChanged)
{
    if (selected_ && !document_->world().find(*selected_)) {
        selected_.reset();
    }
    if (hierarchyChanged) {
        rebuildHierarchy();
    }
    emit documentStateChanged();
    emit selectionChanged();
}

void StudioDocument::replaceDocument(std::unique_ptr<SceneDocument> document, const QUrl& url)
{
    document_ = std::move(document);
    selected_.reset();
    url_ = url;
    publishEdit(true);
}

void StudioDocument::setError(QString error)
{
    if (error_ != error) {
        error_ = std::move(error);
        emit errorMessageChanged();
    }
}
