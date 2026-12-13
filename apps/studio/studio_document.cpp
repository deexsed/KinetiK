#include "studio_document.hpp"
#include "studio_uuid.hpp"

#include <kinetik/physics/jolt_runtime.hpp>
#include <kinetik/physics/simulation_world.hpp>
#include <kinetik/serialization/prefab.hpp>
#include <kinetik/serialization/scene.hpp>

#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {

using kinetik::core::Uuid;
using kinetik::studio::newUuid;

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
    if (!url.isLocalFile() || file.isEmpty() || file.contains(QChar::Null) || url.hasQuery() || url.hasFragment()) {
        throw std::runtime_error{"Choose a local file"};
    }
    return file;
}

void publishFile(const QString& path, std::string_view bytes)
{
    QSaveFile output{path};
    const auto size = static_cast<qint64>(bytes.size());
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes.data(), size) != size || !output.commit()) {
        throw std::runtime_error{output.errorString().toUtf8().toStdString()};
    }
}

float representableValue(double value, const char* diagnostic)
{
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max()) {
        throw std::runtime_error{diagnostic};
    }
    return static_cast<float>(value);
}

float coordinate(double value)
{
    return representableValue(value, "Position must contain finite coordinates representable in metres");
}

constexpr auto scaleDiagnostic = "Local scale is outside the representable range";

float scaleComponent(double value)
{
    const auto converted = representableValue(value, scaleDiagnostic);
    if (value != 0.0 && converted == 0.0f) {
        throw std::runtime_error{scaleDiagnostic};
    }
    return converted;
}

float wrappedDegrees(double value)
{
    if (!std::isfinite(value)) {
        throw std::runtime_error{"Local rotation requires finite angles in degrees"};
    }
    const auto wrapped = std::remainder(value, 360.0);
    return static_cast<float>(wrapped == -180.0 ? 180.0 : wrapped);
}

using Vector = std::array<double, 3>;
using Axes = std::array<Vector, 3>;

Vector cross(const Vector& a, const Vector& b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

double dot(const Vector& a, const Vector& b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Vector rotationAxis(const kinetik::world::LocalTransform& local, std::size_t axis)
{
    const auto& [x, y, z, w] = local.rotation;
    const Vector quaternion{x, y, z};
    const auto coefficient = 2.0 / (dot(quaternion, quaternion) + static_cast<double>(w) * w);
    Vector direction{};
    direction[axis] = 1.0;
    const auto perpendicular = cross(quaternion, direction);
    const auto doubleCross = cross(quaternion, perpendicular);
    for (std::size_t component = 0; component < direction.size(); ++component) {
        direction[component] += coefficient * (w * perpendicular[component] + doubleCross[component]);
    }
    return direction;
}

struct ParentBasis {
    Axes columns{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    Axes inverseRows = columns;
    Vector columnScales{1, 1, 1};
};

constexpr double determinantTolerance = 64.0 * std::numeric_limits<double>::epsilon();

std::optional<ParentBasis> invertibleParentBasis(const kinetik::world::World& world, const Uuid& id)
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
    for (std::size_t axis = 0; axis < basis.columns.size(); ++axis) {
        auto& column = basis.columns[axis];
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
    const auto& [x, y, z] = basis.columns;
    basis.inverseRows = {cross(y, z), cross(z, x), cross(x, y)};
    const auto determinant = dot(x, basis.inverseRows[0]);
    // Near-collinear equilibrated columns do not define a stable inverse.
    if (std::abs(determinant) <= determinantTolerance) {
        return std::nullopt;
    }
    for (auto& row : basis.inverseRows) {
        for (auto& component : row) {
            component /= determinant;
        }
    }
    return basis;
}

std::optional<Vector> worldDirection(const ParentBasis& parent, const Vector& direction)
{
    Vector weights;
    for (std::size_t axis = 0; axis < weights.size(); ++axis) {
        weights[axis] = parent.columnScales[axis] * std::clamp(direction[axis], -1.0, 1.0);
    }
    const auto largest = std::max({std::abs(weights[0]), std::abs(weights[1]), std::abs(weights[2])});
    if (largest == 0.0) {
        return std::nullopt;
    }
    Vector result{};
    for (std::size_t axis = 0; axis < weights.size(); ++axis) {
        const auto weight = weights[axis] / largest;
        for (std::size_t component = 0; component < result.size(); ++component) {
            result[component] += weight * parent.columns[axis][component];
        }
    }
    const auto length = std::hypot(result[0], result[1], result[2]);
    if (length == 0.0) {
        return std::nullopt;
    }
    for (auto& component : result) {
        component /= length;
    }
    return result;
}

} // namespace

struct StudioDocument::PlaySession {
    using Clock = kinetik::core::MonotonicClock;
    using SignedTicks = std::chrono::duration<std::int64_t, kinetik::core::SimulationTicks::period>;
    using Duration = std::common_type_t<Clock::duration, SignedTicks>;
    kinetik::physics::JoltRuntime runtime;
    std::unique_ptr<kinetik::physics::SimulationWorld> simulation;
    std::optional<Uuid> editorSelection;
    Clock::time_point lastFrame;
    Duration remainder{};

    PlaySession(const kinetik::world::World& source, std::optional<Uuid> selection)
        : simulation{std::make_unique<kinetik::physics::SimulationWorld>(runtime, source)}, editorSelection{selection}
    {}
};

StudioDocument::StudioDocument(QObject* parent)
    : QAbstractListModel{parent}, document_{std::make_unique<SceneDocument>(newUuid())}
{
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_, &QTimer::timeout, this, [this] {
        if (!playing() || paused()) {
            return;
        }
        const auto now = PlaySession::Clock::now();
        constexpr PlaySession::Duration tick = kinetik::core::simulationStep;
        // Ignore long stalls instead of monopolizing the event loop with catch-up work.
        play_->remainder += std::min<PlaySession::Duration>(now - play_->lastFrame, tick * 4);
        play_->lastFrame = now;
        const int steps = static_cast<int>(play_->remainder / tick);
        play_->remainder %= tick;
        if (steps > 0) {
            advanceSimulation(steps);
        }
    });
}

StudioDocument::~StudioDocument() = default;

const kinetik::world::World& StudioDocument::displayWorld() const noexcept
{
    return play_ ? play_->simulation->world() : document_->world();
}

kinetik::world::Lighting StudioDocument::lighting() const noexcept
{
    return lightingPreview_.value_or(displayWorld().lighting());
}

bool StudioDocument::previewLighting(int field, float value)
{
    return attempt([&] {
        auto light = document_->world().lighting();
        switch (field) {
        case SunAzimuth: light.azimuthDegrees = value; break;
        case SunElevation: light.elevationDegrees = value; break;
        case SunIntensity: light.intensity = value; break;
        case AmbientLight: light.ambient = value; break;
        case Exposure: light.exposure = value; break;
        default: throw std::runtime_error{"Unknown lighting field"};
        }
        if (!kinetik::world::validLighting(light)) {
            throw std::runtime_error{"Lighting value is outside its allowed range"};
        }
        if (light != lighting()) {
            lightingPreview_ = light;
            emit lightingChanged();
        }
    });
}

void StudioDocument::cancelLighting()
{
    if (lightingPreview_) {
        lightingPreview_.reset();
        emit lightingChanged();
    }
}

bool StudioDocument::commitLighting()
{
    return attempt([&] {
        if (lightingPreview_ && document_->setLighting(*lightingPreview_)) {
            publishEdit(false);
        } else {
            cancelLighting();
        }
    });
}

bool StudioDocument::resetLighting()
{
    return attempt([&] {
        cancelLighting();
        if (document_->setLighting({})) {
            publishEdit(false);
        }
    });
}

qulonglong StudioDocument::simulationTick() const noexcept
{
    return play_ ? play_->simulation->elapsed().count() : 0;
}

int StudioDocument::contactCount() const noexcept
{
    return play_ ? static_cast<int>(play_->simulation->contacts().size()) : 0;
}

QString StudioDocument::runtimeSelection() const
{
    if (!play_ || !selected_) {
        return {};
    }
    const auto position = selectedWorldPosition();
    if (!position) {
        return {};
    }
    const auto components = [](float x, float y, float z) {
        const auto rounded = [](float value) { return std::abs(value) < 0.0005f ? 0.0f : value; };
        return QStringLiteral("\nX   %L1\nY   %L2\nZ   %L3")
            .arg(rounded(x), 0, 'f', 3).arg(rounded(y), 0, 'f', 3).arg(rounded(z), 0, 'f', 3);
    };
    auto result = tr("Position (m)") + components(position->x(), position->y(), position->z());
    const auto states = play_->simulation->bodies();
    const auto body = std::ranges::find(states, *selected_, &kinetik::physics::BodyState::id);
    if (body != states.end()) {
        const auto& v = body->velocityMps;
        result += tr("\n\nVelocity (m/s)") + components(v[0], v[1], v[2]);
    }
    return result;
}

int StudioDocument::runtimeSegmentHealth() const
{
    if (!play_ || !selected_) {
        return -1;
    }
    const auto states = play_->simulation->segments();
    const auto it = std::ranges::lower_bound(states, *selected_, {}, &kinetik::physics::SegmentState::id);
    return it != states.end() && it->id == *selected_ ? static_cast<int>(it->health) : -1;
}

bool StudioDocument::damageSelectedSegment(const QString& expectedId, double amount)
{
    if (!play_ || !selected_ || expectedId != selectedId() || !std::isfinite(amount) ||
        amount < 1 || amount > maxSegmentHealth() || std::trunc(amount) != amount ||
        !play_->simulation->queueDamage(*selected_, static_cast<std::uint32_t>(amount))) {
        return false;
    }
    return !paused() || singleStep();
}

void StudioDocument::publishPlayState()
{
    cancelLighting();
    emit playStateChanged();
    emit documentStateChanged();
    emit selectionChanged();
    emit simulationChanged();
}

void StudioDocument::runSimulation()
{
    play_->lastFrame = PlaySession::Clock::now();
    timer_.start(16);
    setError({});
    publishPlayState();
}

bool StudioDocument::play()
{
    if (playing() && !paused()) {
        return false;
    }
    try {
        if (!playing()) {
            play_ = std::make_unique<PlaySession>(document_->world(), selected_);
        }
    } catch (const std::exception& error) {
        setError(QString::fromUtf8(error.what()));
        return false;
    }
    runSimulation();
    return true;
}

bool StudioDocument::pause()
{
    if (!playing() || paused()) {
        return false;
    }
    timer_.stop();
    publishPlayState();
    return true;
}

bool StudioDocument::restart()
{
    if (!playing()) {
        return false;
    }
    try {
        play_->simulation = std::make_unique<kinetik::physics::SimulationWorld>(play_->runtime, document_->world());
    } catch (const std::exception& error) {
        setError(QString::fromUtf8(error.what()));
        return false;
    }
    play_->remainder = {};
    runSimulation();
    return true;
}

bool StudioDocument::advanceSimulation(int steps)
{
    try {
        for (int i = 0; i < steps; ++i) {
            play_->simulation->step();
            for (const auto& change : play_->simulation->segmentChanges()) {
                if (change.remaining.health == 0) {
                    emit segmentDestroyed(uuidText(change.remaining.id), change.tick.count());
                }
            }
        }
    } catch (const std::exception& error) {
        stop();
        setError(QString::fromUtf8(error.what()));
        return false;
    }
    emit simulationChanged();
    return true;
}

bool StudioDocument::singleStep()
{
    return paused() && advanceSimulation(1);
}

bool StudioDocument::stop()
{
    if (!playing()) {
        return false;
    }
    timer_.stop();
    selected_ = play_->editorSelection;
    play_.reset();
    setError({});
    publishPlayState();
    return true;
}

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

int StudioDocument::selectedRow() const
{
    if (!selected_) {
        return -1;
    }
    const auto row = std::ranges::find(rows_, uuidText(*selected_), &Row::id);
    return row == rows_.end() ? -1 : static_cast<int>(row - rows_.begin());
}

void StudioDocument::selectRow(int row)
{
    if (row >= 0 && row < rowCount()) {
        setSelectedId(rows_[static_cast<std::size_t>(row)].id);
    }
}

QString StudioDocument::selectedName() const
{
    const auto& world = displayWorld();
    if (selected_) {
        if (const auto entity = world.find(*selected_)) {
            if (const auto name = world.entityName(*entity).value()) {
                return QString::fromUtf8(name->data(), static_cast<qsizetype>(name->size()));
            }
        }
    }
    return {};
}

QString StudioDocument::selectedDisplayName() const
{
    const auto row = selectedRow();
    return row < 0 ? QString{} : rows_[static_cast<std::size_t>(row)].name;
}

bool StudioDocument::renameSelected(const QString& expectedId, const QString& name)
{
    return attempt([&] {
        if (!selected_ || expectedId != selectedId()) {
            throw std::runtime_error{"The selected entity changed before renaming"};
        }
        const auto normalized = name.trimmed();
        if (!normalized.isValidUtf16()) {
            throw std::runtime_error{"Use a valid Unicode entity name"};
        }
        if (document_->setName(*selected_, normalized.isEmpty()
                ? std::nullopt : std::optional{normalized.toUtf8().toStdString()})) {
            publishEdit(true);
        }
    });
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
            if (playing()) {
                emit simulationChanged();
            }
        }
    }, true);
}

std::optional<StudioDocument::LocalTransform> StudioDocument::selectedTransform() const
{
    if (selected_) {
        const auto& world = displayWorld();
        if (const auto handle = world.find(*selected_)) {
            return world.localTransform(*handle).value_or(std::nullopt);
        }
    }
    return std::nullopt;
}

StudioDocument::LocalTransform StudioDocument::transformForEdit(const QString& expectedId) const
{
    if (expectedId != selectedId()) {
        throw std::runtime_error{"Selection changed during the transform edit"};
    }
    const auto local = selectedTransform();
    if (!local) {
        throw std::runtime_error{"Select an entity with a transform"};
    }
    return *local;
}

bool StudioDocument::hasSelectedTransform() const
{
    return selectedTransform().has_value();
}

QString StudioDocument::selectedParentId() const
{
    if (selected_) {
        const auto& world = displayWorld();
        if (const auto handle = world.find(*selected_)) {
            if (const auto parent = world.parent(*handle).value_or(std::nullopt)) {
                return uuidText(world.uuid(*parent).value());
            }
        }
    }
    return {};
}

QString StudioDocument::selectedParentName() const
{
    const auto row = std::ranges::find(rows_, selectedParentId(), &Row::id);
    return row == rows_.end() ? QString{} : row->name;
}

QVector3D StudioDocument::selectedPosition() const
{
    const auto local = selectedTransform();
    return local ? QVector3D{local->position[0], local->position[1], local->position[2]} : QVector3D{};
}

QQuaternion StudioDocument::selectedRotation() const
{
    if (const auto local = selectedTransform()) {
        const auto& [x, y, z, w] = local->rotation;
        return {w, x, y, z};
    }
    return {};
}

QVector3D StudioDocument::selectedRotationDegrees() const
{
    return selectedRotation().toEulerAngles();
}

QVector3D StudioDocument::selectedScale() const
{
    if (const auto local = selectedTransform()) {
        const auto& [x, y, z] = local->scale;
        return {x, y, z};
    }
    return {1, 1, 1};
}

std::optional<QVector3D> StudioDocument::selectedWorldPosition() const
{
    if (!selected_) {
        return std::nullopt;
    }
    const auto& world = displayWorld();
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
    return selected_ && selectedTransform() && invertibleParentBasis(document_->world(), *selected_);
}

bool StudioDocument::translateSelectedWorld(const QString& expectedId, const QVector3D& worldDelta)
{
    return attempt([&] {
        auto local = transformForEdit(expectedId);
        const auto basis = invertibleParentBasis(document_->world(), *selected_);
        if (!basis) {
            throw std::runtime_error{"The parent transform cannot be inverted for a world-space move"};
        }
        const Vector delta{worldDelta.x(), worldDelta.y(), worldDelta.z()};
        for (std::size_t axis = 0; axis < local.position.size(); ++axis) {
            const auto displacement = dot(basis->inverseRows[axis], delta) / basis->columnScales[axis];
            local.position[axis] = coordinate(local.position[axis] + displacement);
        }
        applySelectedTransform(local);
    });
}

std::optional<Axes> StudioDocument::selectedLocalAxes() const
{
    const auto local = selectedTransform();
    if (!local) {
        return std::nullopt;
    }
    const auto parent = invertibleParentBasis(document_->world(), *selected_);
    if (!parent) {
        return std::nullopt;
    }

    Axes axes;
    for (std::size_t axis = 0; axis < axes.size(); ++axis) {
        const auto world = worldDirection(*parent, rotationAxis(*local, axis));
        if (!world) {
            return std::nullopt;
        }
        axes[axis] = *world;
    }
    const auto& [first, second, third] = axes;
    if (std::abs(dot(first, cross(second, third))) <= determinantTolerance) {
        return std::nullopt;
    }
    return axes;
}

bool StudioDocument::rotateSelectedLocal(const QString& expectedId, std::size_t axis, double radians)
{
    return attempt([&] {
        auto local = transformForEdit(expectedId);
        if (axis >= local.position.size() || !std::isfinite(radians)) {
            throw std::runtime_error{"Local rotation requires a valid axis and a finite angle"};
        }
        if (!invertibleParentBasis(document_->world(), *selected_)) {
            throw std::runtime_error{"The parent transform cannot be inverted for a local rotation"};
        }
        const auto angle = std::remainder(radians, 2.0 * std::numbers::pi);
        if (angle == 0.0) {
            return;
        }
        Vector delta{};
        delta[axis] = std::sin(angle / 2.0);
        const auto deltaW = std::cos(angle / 2.0);
        const auto& [x, y, z, w] = local.rotation;
        const Vector vector{x, y, z};
        const auto productCross = cross(vector, delta);
        const auto nextW = w * deltaW - dot(vector, delta);
        Vector next;
        for (std::size_t component = 0; component < next.size(); ++component) {
            next[component] = w * delta[component] + deltaW * vector[component] + productCross[component];
        }
        const auto length = std::sqrt(dot(next, next) + nextW * nextW);
        local.rotation = {static_cast<float>(next[0] / length), static_cast<float>(next[1] / length),
                          static_cast<float>(next[2] / length), static_cast<float>(nextW / length)};
        applySelectedTransform(local);
    });
}

StudioDocument::LocalTransform StudioDocument::scaledTransform(const QString& expectedId, std::size_t axis,
                                                                double factor, double anchor) const
{
    auto local = transformForEdit(expectedId);
    if (axis >= local.scale.size() || !std::isfinite(anchor) || !std::isfinite(factor) || factor <= 0.0) {
        throw std::runtime_error{"Local scale requires a valid axis, finite anchor and positive finite factor"};
    }
    if (!invertibleParentBasis(document_->world(), *selected_)) {
        throw std::runtime_error{"The parent transform cannot be inverted for a local scale edit"};
    }
    const auto previous = local.scale[axis];
    const auto next = scaleComponent(previous == 0.0f ? std::max(0.0, factor - 1.0) : previous * factor);
    if (next == 0.0f && previous != 0.0f) {
        throw std::runtime_error{scaleDiagnostic};
    }
    const auto offset = (static_cast<double>(previous) - next) * anchor;
    const auto direction = rotationAxis(local, axis);
    for (std::size_t component = 0; component < local.position.size(); ++component) {
        local.position[component] = coordinate(local.position[component] + direction[component] * offset);
    }
    local.scale[axis] = next;
    return local;
}

bool StudioDocument::scaleSelectedLocal(const QString& expectedId, std::size_t axis, double factor, double anchor)
{
    return attempt([&] { applySelectedTransform(scaledTransform(expectedId, axis, factor, anchor)); });
}

std::optional<StudioDocument::LocalTransform> StudioDocument::previewScaleSelectedLocal(
    const QString& expectedId, std::size_t axis, double factor, double anchor) const
{
    try {
        return scaledTransform(expectedId, axis, factor, anchor);
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

template <class Operation>
bool StudioDocument::attempt(Operation&& operation, bool selectionOnly)
{
    if (playing() && !selectionOnly) {
        setError(tr("Stop playback before editing the scene."));
        return false;
    }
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
        cancelLighting();
        const auto path = localFile(file);
        std::ostringstream stream;
        kinetik::serialization::saveScene(stream, document_->id(), document_->world());
        publishFile(path, stream.view());
        url_ = file;
        document_->markSaved();
        emit documentStateChanged();
    });
}

bool StudioDocument::savePrefab(const QUrl& file)
{
    return attempt([&] {
        if (!selected_) {
            throw std::runtime_error{"Select an entity for the prefab"};
        }
        const auto path = localFile(file);
        const auto id = QFileInfo::exists(path)
            ? kinetik::serialization::loadPrefab(std::filesystem::path{path.toStdWString()}).id
            : newUuid();
        const auto prefab = document_->copyPrefab(*selected_, id);
        std::ostringstream stream;
        kinetik::serialization::savePrefab(stream, prefab.id, *prefab.world);
        publishFile(path, stream.view());
    });
}

bool StudioDocument::placePrefab(const QUrl& file)
{
    return attempt([&] {
        const auto prefab = kinetik::serialization::loadPrefab(
            std::filesystem::path{localFile(file).toStdWString()});
        std::vector<Uuid> ids;
        prefab.world->forEach([&ids](const auto&, const auto&) { ids.push_back(newUuid()); });
        selected_ = document_->instantiatePrefab(prefab, ids);
        publishEdit(true);
    });
}

QString StudioDocument::selectedMeshAsset() const
{
    if (selected_) {
        const auto& world = displayWorld();
        if (const auto entity = world.find(*selected_)) {
            if (const auto asset = world.meshAsset(*entity); asset && *asset) {
                return uuidText(**asset);
            }
        }
    }
    return {};
}

int StudioDocument::selectedSurfaceFinish() const
{
    const auto& world = displayWorld();
    const auto entity = selected_ ? world.find(*selected_) : std::nullopt;
    const auto finish = entity ? world.surfaceFinish(*entity).value_or(std::nullopt) : std::nullopt;
    return finish ? static_cast<int>(*finish) + 1 : 0;
}

bool StudioDocument::setSelectedSurfaceFinish(const QString& expectedId, int index)
{
    return attempt([&] {
        if (!selected_ || expectedId != selectedId()) {
            throw std::runtime_error{"Surface finish selection changed"};
        }
        if (index < 0 || index > static_cast<int>(kinetik::world::surfaceFinishes.size())) {
            throw std::runtime_error{"Invalid surface finish"};
        }
        std::optional<kinetik::world::SurfaceFinish> finish;
        if (index != 0) {
            finish = kinetik::world::surfaceFinishes[static_cast<std::size_t>(index - 1)];
        }
        if (document_->setSurfaceFinish(*selected_, finish)) {
            publishEdit(false);
        }
    });
}

std::vector<StudioDocument::MeshInstance> StudioDocument::meshInstances() const
{
    return meshInstances(std::nullopt, nullptr);
}

std::vector<StudioDocument::MeshInstance> StudioDocument::meshInstances(const QString& expectedId,
                                                                       const LocalTransform& preview) const
{
    const auto& world = displayWorld();
    const auto selected = selected_ && selectedId() == expectedId ? world.find(*selected_) : std::nullopt;
    return selected ? meshInstances(selected, &preview) : std::vector<MeshInstance>{};
}

std::vector<StudioDocument::MeshInstance> StudioDocument::selectedMeshInstancesLocal(const QString& expectedId) const
{
    const auto& world = displayWorld();
    const auto selected = selected_ && selectedId() == expectedId ? world.find(*selected_) : std::nullopt;
    return selected ? meshInstances(selected, nullptr) : std::vector<MeshInstance>{};
}

std::vector<StudioDocument::MeshInstance> StudioDocument::meshInstances(
    std::optional<kinetik::world::EntityHandle> edited, const LocalTransform* preview) const
{
    const auto& world = displayWorld();
    std::vector<MeshInstance> instances;
    const auto matrixFor = [&](const auto& entity) -> std::optional<kinetik::world::AffineMatrix> {
        if (edited && !preview) {
            return world.localMatrixInSubtree(entity, *edited);
        }
        const auto matrix = edited ? world.worldMatrixWithLocal(entity, *edited, *preview) : world.worldMatrix(entity);
        if (matrix) {
            return *matrix;
        }
        return std::nullopt;
    };
    world.forEach([&](const auto& entity, const auto& id) {
        if (const auto asset = world.meshAsset(entity); asset && *asset) {
            if (const auto matrix = matrixFor(entity)) {
                instances.push_back({**asset, *matrix, id, world.surfaceFinish(entity).value()});
            }
        }
    });
    return instances;
}

std::optional<std::array<double, 2>> StudioDocument::selectedColliderInterval(const QString& expectedId,
                                                                              std::size_t axis) const
{
    const auto& world = displayWorld();
    const auto selected = selected_ && selectedId() == expectedId ? world.find(*selected_) : std::nullopt;
    if (!selected || axis >= 3) {
        return std::nullopt;
    }
    constexpr auto infinity = std::numeric_limits<double>::infinity();
    std::array range{infinity, -infinity};
    world.forEach([&](const auto& entity, const auto&) {
        if (const auto box = world.boxCollider(entity).value()) {
            if (const auto matrix = world.localMatrixInSubtree(entity, *selected)) {
                double radius = 0;
                for (std::size_t column = 0; column < 3; ++column) {
                    radius += std::abs((*matrix)[4 * column + axis]) * (*box)[column];
                }
                const auto middle = (*matrix)[12 + axis];
                range[0] = std::min(range[0], middle - radius);
                range[1] = std::max(range[1], middle + radius);
            }
        }
    });
    return std::ranges::all_of(range, [](double value) { return std::isfinite(value); })
        ? std::optional{range} : std::nullopt;
}

bool StudioDocument::setSelectedMeshAsset(const QString& assetId)
{
    return attempt([&] {
        if (!selected_) {
            throw std::runtime_error{"Select an entity for the mesh"};
        }
        const auto asset = assetId.isEmpty() ? std::nullopt : std::optional{parseId(assetId)};
        if (document_->setMeshAsset(*selected_, asset)) {
            publishEdit(true);
        }
    });
}

std::optional<kinetik::world::BoxHalfExtents> StudioDocument::selectedBox() const
{
    const auto& world = displayWorld();
    if (selected_) {
        if (const auto entity = world.find(*selected_)) {
            return world.boxCollider(*entity).value_or(std::nullopt);
        }
    }
    return std::nullopt;
}

bool StudioDocument::hasSelectedBoxCollider() const
{
    return selectedBox().has_value();
}

QVector3D StudioDocument::selectedBoxHalfExtents() const
{
    if (const auto box = selectedBox()) {
        return {(*box)[0], (*box)[1], (*box)[2]};
    }
    return {};
}

void StudioDocument::applySelectedBox(std::optional<kinetik::world::BoxHalfExtents> box)
{
    if (!selected_) {
        throw std::runtime_error{"Select an entity for the box collider"};
    }
    if (document_->setBoxCollider(*selected_, box)) {
        publishEdit(true);
    }
}

bool StudioDocument::setSelectedBoxCollider(double x, double y, double z)
{
    return attempt([&] {
        constexpr auto diagnostic = "Box collider half-extents must be finite and positive";
        applySelectedBox(kinetik::world::BoxHalfExtents{
            representableValue(x, diagnostic), representableValue(y, diagnostic), representableValue(z, diagnostic)});
    });
}

bool StudioDocument::removeSelectedBoxCollider()
{
    return attempt([&] { applySelectedBox(std::nullopt); });
}

std::optional<kinetik::world::RigidBody> StudioDocument::selectedBody() const
{
    const auto& world = displayWorld();
    const auto entity = selected_ ? world.find(*selected_) : std::nullopt;
    return entity ? world.rigidBody(*entity).value_or(std::nullopt) : std::nullopt;
}

void StudioDocument::applySelectedBody(const QString& expectedId, std::optional<kinetik::world::RigidBody> body)
{
    if (!selected_ || expectedId != selectedId()) {
        throw std::runtime_error{"Rigid body selection changed"};
    }
    if (document_->setRigidBody(*selected_, body)) {
        publishEdit(false);
    }
}

bool StudioDocument::setSelectedRigidBody(const QString& expectedId, int motion, double massKg, double friction,
                                          double restitution, bool continuous)
{
    return attempt([&] {
        constexpr auto diagnostic = "Rigid body settings must be finite and representable";
        applySelectedBody(expectedId, kinetik::world::RigidBody{
            static_cast<kinetik::world::MotionType>(motion), representableValue(massKg, diagnostic),
            representableValue(friction, diagnostic), representableValue(restitution, diagnostic), continuous});
    });
}

bool StudioDocument::removeSelectedRigidBody(const QString& expectedId)
{
    return attempt([&] { applySelectedBody(expectedId, std::nullopt); });
}

std::optional<kinetik::world::DestructibleSegment> StudioDocument::selectedSegment() const
{
    const auto& world = displayWorld();
    const auto entity = selected_ ? world.find(*selected_) : std::nullopt;
    return entity ? world.destructibleSegment(*entity).value_or(std::nullopt) : std::nullopt;
}

void StudioDocument::applySelectedSegment(const QString& expectedId,
                                          std::optional<kinetik::world::DestructibleSegment> segment)
{
    if (!selected_ || expectedId != selectedId()) {
        throw std::runtime_error{"Segment selection changed"};
    }
    const bool changesLabel = segment.has_value() != hasSelectedDestructibleSegment();
    if (document_->setDestructibleSegment(*selected_, segment)) {
        publishEdit(changesLabel);
    }
}

bool StudioDocument::setSelectedDestructibleSegment(const QString& expectedId, double health, double debrisCount)
{
    return attempt([&] {
        const auto count = [](double value) {
            if (!(value >= 0 && value <= std::numeric_limits<std::uint32_t>::max()) || std::trunc(value) != value) {
                throw std::runtime_error{"Health and debris count must be whole nonnegative numbers"};
            }
            return static_cast<std::uint32_t>(value);
        };
        applySelectedSegment(expectedId, kinetik::world::DestructibleSegment{count(health), count(debrisCount)});
    });
}

bool StudioDocument::removeSelectedDestructibleSegment(const QString& expectedId)
{
    return attempt([&] { applySelectedSegment(expectedId, std::nullopt); });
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

bool StudioDocument::setSelectedRotationDegrees(double x, double y, double z)
{
    return attempt([&] {
        auto local = transformForEdit(selectedId());
        const QVector3D angles{wrappedDegrees(x), wrappedDegrees(y), wrappedDegrees(z)};
        const auto& [oldX, oldY, oldZ, oldW] = local.rotation;
        const QQuaternion previous{oldW, oldX, oldY, oldZ};
        const auto current = previous.toEulerAngles();
        // Converting the inspector's current Euler angles back to a quaternion can round differently.
        if (angles == QVector3D{wrappedDegrees(current.x()), wrappedDegrees(current.y()), wrappedDegrees(current.z())}) {
            return;
        }
        const auto rotation = QQuaternion::fromEulerAngles(angles).normalized();
        const auto sign = QQuaternion::dotProduct(previous, rotation) < 0.0f ? -1.0f : 1.0f;
        local.rotation = {sign * rotation.x(), sign * rotation.y(), sign * rotation.z(), sign * rotation.scalar()};
        applySelectedTransform(local);
    });
}

bool StudioDocument::setSelectedScale(double x, double y, double z)
{
    return attempt([&] {
        auto local = transformForEdit(selectedId());
        local.scale = {scaleComponent(x), scaleComponent(y), scaleComponent(z)};
        applySelectedTransform(local);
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
    if (lightingPreview_) {
        cancelLighting();
        return true;
    }
    return attempt([&] { if (document_->undo()) { publishEdit(true); } });
}

bool StudioDocument::redo()
{
    cancelLighting();
    return attempt([&] { if (document_->redo()) { publishEdit(true); } });
}

void StudioDocument::rebuildHierarchy()
{
    const auto& world = displayWorld();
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
        const auto entity = world.find(id).value();
        const auto customName = world.entityName(entity).value();
        const auto number = rows.size() + 1;
        QString name;
        if (customName) {
            name = QString::fromUtf8(customName->data(), static_cast<qsizetype>(customName->size()));
        } else if (world.destructibleSegment(entity).value()) {
            name = tr("Segment %1").arg(number);
        } else if (world.meshAsset(entity).value()) {
            name = tr("Mesh %1").arg(number);
        } else if (world.boxCollider(entity).value()) {
            name = tr("Box Collider %1").arg(number);
        } else {
            name = tr("Object %1").arg(number);
        }
        rows.push_back({uuidText(id), std::move(name), depth});
        queueChildren(id, depth + 1);
    }
    beginResetModel();
    rows_ = std::move(rows);
    endResetModel();
}

void StudioDocument::publishEdit(bool hierarchyChanged)
{
    lightingPreview_.reset();
    if (selected_ && !document_->world().find(*selected_)) {
        selected_.reset();
    }
    if (hierarchyChanged) {
        rebuildHierarchy();
    }
    emit documentStateChanged();
    emit selectionChanged();
    emit lightingChanged();
    emit worldChanged();
}

void StudioDocument::replaceDocument(std::unique_ptr<SceneDocument> document, const QUrl& url)
{
    document_ = std::move(document);
    selected_.reset();
    url_ = url;
    publishEdit(true);
    emit sceneReplaced();
}

void StudioDocument::setError(QString error)
{
    if (error_ != error) {
        error_ = std::move(error);
        emit errorMessageChanged();
    }
}
