#include <kinetik/serialization/scene.hpp>
#include <kinetik/serialization/prefab.hpp>

#include <kinetik/core/file.hpp>
#include <kinetik/world/component_schema.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <ostream>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kinetik::serialization {
namespace {

using Json = nlohmann::json;
constexpr int maxJsonDepth = 16;

struct DocumentSchema {
    std::string_view name;
    std::string_view idField;
    unsigned version;
    bool supportsLighting;
};

constexpr DocumentSchema sceneSchema{"scene", "sceneId", 1, true};
constexpr DocumentSchema prefabSchema{"prefab", "prefabId", 1, false};

struct TransformRecord {
    world::LocalTransform local;
    std::optional<core::Uuid> parent;
};

struct EntityRecord {
    core::Uuid id;
    std::optional<TransformRecord> transform;
    std::optional<core::Uuid> meshAsset;
    std::optional<world::SurfaceFinish> finish;
    std::optional<world::BoxHalfExtents> boxCollider;
    std::optional<world::RigidBody> rigidBody;
    std::optional<world::DestructibleSegment> segment;
    std::optional<std::string> name;
};

void requireFields(const Json& value, std::initializer_list<std::string_view> fields, std::string_view context)
{
    if (!value.is_object() || value.size() != fields.size() ||
        !std::ranges::all_of(fields, [&](std::string_view field) { return value.contains(field); })) {
        throw std::runtime_error{"Invalid fields in " + std::string{context}};
    }
}

Json parseDocument(const std::vector<std::byte>& bytes, std::string_view name)
{
    if (std::ranges::contains(bytes, std::byte{0})) {
        throw std::runtime_error{std::string{name} + " JSON contains a NUL byte"};
    }
    std::vector<std::set<std::string>> objectKeys;
    const auto* first = reinterpret_cast<const char*>(bytes.data());
    try {
        return Json::parse(first, first + bytes.size(), [&](int depth, Json::parse_event_t event, Json& token) {
            if (depth > maxJsonDepth) {
                throw std::runtime_error{std::string{name} + " JSON nesting exceeds the depth limit"};
            }
            switch (event) {
            case Json::parse_event_t::object_start:
                objectKeys.emplace_back();
                break;
            case Json::parse_event_t::object_end:
                objectKeys.pop_back();
                break;
            case Json::parse_event_t::key:
                if (!objectKeys.back().insert(token.get_ref<const std::string&>()).second) {
                    throw std::runtime_error{"Duplicate key in " + std::string{name} + " JSON"};
                }
                break;
            default:
                break;
            }
            return true;
        });
    } catch (const Json::exception&) {
        throw std::runtime_error{"Invalid UTF-8 JSON in " + std::string{name}};
    }
}

core::Uuid readUuid(const Json& value)
{
    if (!value.is_string()) {
        throw std::runtime_error{"Scene UUID must be a string"};
    }
    return core::parseUuid(value.get_ref<const std::string&>());
}

float readFloat(const Json& item)
{
    if (!item.is_number()) {
        throw std::runtime_error{"Scene component value must be a number"};
    }
    const auto number = item.get<double>();
    constexpr auto maxFloat = static_cast<double>(std::numeric_limits<float>::max());
    if (!std::isfinite(number) || number < -maxFloat || number > maxFloat) {
        throw std::runtime_error{"Scene component number is out of float range"};
    }
    const auto result = static_cast<float>(number);
    if (result == 0.0f && number != 0.0) {
        throw std::runtime_error{"Scene component number is out of float range"};
    }
    return result;
}

template <std::size_t Count>
std::array<float, Count> readVector(const Json& input)
{
    if (!input.is_array() || input.size() != Count) {
        throw std::runtime_error{"Invalid scene component vector length"};
    }
    std::array<float, Count> result{};
    std::ranges::transform(input, result.begin(), readFloat);
    return result;
}

constexpr std::array<std::string_view, 3> finishNames{"chalk", "clay", "graphite"};
static_assert(finishNames.size() == world::surfaceFinishes.size());

std::optional<world::SurfaceFinish> readFinish(const Json& component)
{
    if (!component.contains("finish")) {
        requireFields(component, {"type", "version", "asset"}, "the mesh component");
        return std::nullopt;
    }
    requireFields(component, {"type", "version", "asset", "finish"}, "the mesh component");
    const auto& finish = component.at("finish");
    if (finish.is_string()) {
        const auto found = std::ranges::find(finishNames, finish.get_ref<const std::string&>());
        if (found != finishNames.end()) {
            return world::surfaceFinishes[static_cast<std::size_t>(found - finishNames.begin())];
        }
    }
    throw std::runtime_error{"Invalid mesh surface finish"};
}

constexpr std::array<std::string_view, 3> motionNames{"static", "dynamic", "kinematic"};

world::RigidBody readRigidBody(const Json& component)
{
    requireFields(component, {"type", "version", "motion", "massKg", "friction", "restitution", "continuous"},
                  "the rigid body component");
    const auto& motion = component.at("motion");
    const auto& continuous = component.at("continuous");
    if (!motion.is_string() || !continuous.is_boolean()) {
        throw std::runtime_error{"Rigid body requires a motion string and a continuous boolean"};
    }
    const auto found = std::ranges::find(motionNames, motion.get_ref<const std::string&>());
    if (found == motionNames.end()) {
        throw std::runtime_error{"Unknown rigid body motion"};
    }
    return {static_cast<world::MotionType>(found - motionNames.begin()), readFloat(component.at("massKg")),
            readFloat(component.at("friction")), readFloat(component.at("restitution")), continuous.get<bool>()};
}

world::DestructibleSegment readSegment(const Json& component)
{
    requireFields(component, {"type", "version", "health", "debrisCount"}, "the destructible segment component");
    const auto count = [](const Json& value) {
        if (!value.is_number_unsigned() || value.get<std::uint64_t>() > std::numeric_limits<std::uint32_t>::max()) {
            throw std::runtime_error{"Segment health and debris count must be unsigned 32-bit integers"};
        }
        return value.get<std::uint32_t>();
    };
    return {count(component.at("health")), count(component.at("debrisCount"))};
}

TransformRecord readTransform(const Json& component)
{
    requireFields(component, {"type", "version", "position", "rotation", "scale", "parent"}, "the scene component");
    world::LocalTransform local{readVector<3>(component.at("position")), readVector<4>(component.at("rotation")),
                                readVector<3>(component.at("scale"))};
    const auto& parent = component.at("parent");
    return {local, parent.is_null() ? std::nullopt : std::optional{readUuid(parent)}};
}

std::vector<EntityRecord> readEntities(const Json& entities)
{
    if (!entities.is_array() || entities.size() > maxSceneEntities) {
        throw std::runtime_error{"Scene entity array is invalid or exceeds the entity limit"};
    }
    std::vector<EntityRecord> records;
    records.reserve(entities.size());
    for (const auto& entity : entities) {
        requireFields(entity, {"id", "components"}, "the scene entity");
        const auto& components = entity.at("components");
        if (!components.is_array() || components.size() > world::componentSchemas.size()) {
            throw std::runtime_error{"Invalid or duplicate scene component"};
        }
        EntityRecord record{};
        record.id = readUuid(entity.at("id"));
        for (const auto& component : components) {
            const auto type = component.find("type");
            if (type == component.end()) {
                throw std::runtime_error{"Invalid or duplicate scene component"};
            }
            const auto* schema = type->is_string() ? world::findComponentSchema(type->get_ref<const std::string&>()) : nullptr;
            if (!schema) {
                throw std::runtime_error{"Unknown scene component type"};
            }
            const auto version = component.find("version");
            if (version == component.end() || !version->is_number_unsigned() || *version != schema->version) {
                throw std::runtime_error{"Unsupported scene component version"};
            }
            switch (schema->kind) {
            case world::ComponentKind::transform:
                if (record.transform) {
                    throw std::runtime_error{"Invalid or duplicate scene component"};
                }
                record.transform = readTransform(component);
                break;
            case world::ComponentKind::mesh:
                if (record.meshAsset) {
                    throw std::runtime_error{"Invalid or duplicate scene component"};
                }
                record.finish = readFinish(component);
                record.meshAsset = readUuid(component.at("asset"));
                break;
            case world::ComponentKind::boxCollider:
                if (record.boxCollider) {
                    throw std::runtime_error{"Invalid or duplicate scene component"};
                }
                requireFields(component, {"type", "version", "halfExtents"}, "the box collider component");
                record.boxCollider = readVector<3>(component.at("halfExtents"));
                break;
            case world::ComponentKind::rigidBody:
                if (record.rigidBody) {
                    throw std::runtime_error{"Invalid or duplicate scene component"};
                }
                record.rigidBody = readRigidBody(component);
                break;
            case world::ComponentKind::destructibleSegment:
                if (record.segment) {
                    throw std::runtime_error{"Invalid or duplicate scene component"};
                }
                record.segment = readSegment(component);
                break;
            case world::ComponentKind::name:
                if (record.name) {
                    throw std::runtime_error{"Invalid or duplicate scene component"};
                }
                requireFields(component, {"type", "version", "name"}, "the name component");
                if (!component.at("name").is_string()) {
                    throw std::runtime_error{"Entity name must be a string"};
                }
                record.name = component.at("name").get<std::string>();
                break;
            }
        }
        records.push_back(std::move(record));
    }
    return records;
}

std::unique_ptr<world::World> makeWorld(const std::vector<EntityRecord>& records, world::Lighting lighting = {})
{
    auto result = std::make_unique<world::World>();
    if (!result->setLighting(lighting)) {
        throw std::runtime_error{"Invalid scene lighting"};
    }
    std::vector<world::EntityHandle> handles;
    handles.reserve(records.size());
    for (const auto& record : records) {
        const auto handle = result->create(record.id);
        if (!handle) {
            throw std::runtime_error{handle.error() == world::WorldError::duplicateUuid
                                         ? "Duplicate scene entity UUID"
                                         : "Cannot create scene entity"};
        }
        handles.push_back(*handle);
    }
    for (std::size_t i = 0; i < records.size(); ++i) {
        if (const auto& transform = records[i].transform;
            transform && !result->setLocalTransform(handles[i], transform->local)) {
            throw std::runtime_error{"Invalid scene local transform"};
        }
        if (const auto& asset = records[i].meshAsset; asset && !result->setMeshAsset(handles[i], asset)) {
            throw std::runtime_error{"Mesh component requires a Transform and a valid asset UUID"};
        }
        if (const auto finish = records[i].finish; finish && !result->setSurfaceFinish(handles[i], finish)) {
            throw std::runtime_error{"Invalid mesh surface finish"};
        }
        if (const auto& box = records[i].boxCollider; box) {
            if (const auto set = result->setBoxCollider(handles[i], box); !set) {
                throw std::runtime_error{set.error() == world::WorldError::missingTransform
                                             ? "Box collider requires a Transform"
                                             : "Box collider requires finite, positive half extents"};
            }
        }
        if (const auto& body = records[i].rigidBody; body) {
            if (const auto set = result->setRigidBody(handles[i], body); !set) {
                throw std::runtime_error{set.error() == world::WorldError::missingCollider
                                             ? "Rigid body requires a collider"
                                             : "Invalid rigid body mass, friction or restitution"};
            }
        }
        if (const auto& segment = records[i].segment; segment) {
            if (const auto set = result->setDestructibleSegment(handles[i], segment); !set) {
                if (set.error() == world::WorldError::invalidDestructibleSegment) {
                    throw std::runtime_error{"Segment health or debris count exceeds the supported range"};
                }
                throw std::runtime_error{"Destructible segment requires a static box collider"};
            }
        }
        if (const auto& name = records[i].name; name && !result->setEntityName(handles[i], name)) {
            throw std::runtime_error{"Invalid entity name: expected nonempty, bounded, single-line UTF-8 text"};
        }
    }
    for (std::size_t i = 0; i < records.size(); ++i) {
        const auto& transform = records[i].transform;
        if (!transform || !transform->parent) {
            continue;
        }
        const auto parent = result->find(*transform->parent);
        if (!parent) {
            throw std::runtime_error{"Scene transform references an unknown parent UUID"};
        }
        if (const auto attached = result->setParent(handles[i], parent); !attached) {
            if (attached.error() == world::WorldError::movingBodyRequiresRoot) {
                throw std::runtime_error{"Moving rigid body requires a root Transform"};
            }
            throw std::runtime_error{attached.error() == world::WorldError::parentCycle
                                         ? "Scene transform parent cycle"
                                         : "Invalid scene transform parent"};
        }
    }
    return result;
}

std::vector<EntityRecord> readWorldEntities(const world::World& source)
{
    std::vector<EntityRecord> records;
    source.forEach([&](const world::EntityHandle& entity, const core::Uuid& id) {
        if (records.size() == maxSceneEntities) {
            throw std::runtime_error{"Scene exceeds the entity limit"};
        }
        const auto transform = source.localTransform(entity);
        if (!transform) {
            throw std::runtime_error{"Cannot read scene local transform"};
        }
        const auto meshAsset = source.meshAsset(entity);
        if (!meshAsset) {
            throw std::runtime_error{"Cannot read scene mesh asset UUID"};
        }
        const auto finish = source.surfaceFinish(entity);
        if (!finish) {
            throw std::runtime_error{"Cannot read scene mesh surface finish"};
        }
        const auto collider = source.boxCollider(entity);
        if (!collider) {
            throw std::runtime_error{"Cannot read scene box collider"};
        }
        const auto body = source.rigidBody(entity);
        if (!body) {
            throw std::runtime_error{"Cannot read scene rigid body"};
        }
        const auto segment = source.destructibleSegment(entity);
        if (!segment) {
            throw std::runtime_error{"Cannot read scene destructible segment"};
        }
        auto name = source.entityName(entity);
        if (!name) {
            throw std::runtime_error{"Cannot read scene entity name"};
        }
        EntityRecord record{id, std::nullopt, *meshAsset, *finish, *collider, *body, *segment, std::move(*name)};
        if (*transform) {
            record.transform = TransformRecord{**transform, std::nullopt};
            const auto parent = source.parent(entity);
            if (!parent) {
                throw std::runtime_error{"Cannot read scene transform parent"};
            }
            if (*parent) {
                const auto parentId = source.uuid(**parent);
                if (!parentId) {
                    throw std::runtime_error{"Cannot read scene transform parent UUID"};
                }
                record.transform->parent = *parentId;
            }
        }
        records.push_back(std::move(record));
    });
    std::ranges::sort(records, {}, &EntityRecord::id);
    return records;
}

Json writeEntities(const std::vector<EntityRecord>& records)
{
    auto entities = Json::array();
    for (const auto& record : records) {
        auto components = Json::array();
        if (const auto& transform = record.transform) {
            components.push_back({{"type", world::transformSchema.id}, {"version", world::transformSchema.version},
                                  {"position", transform->local.position}, {"rotation", transform->local.rotation},
                                  {"scale", transform->local.scale},
                                  {"parent", transform->parent ? Json(core::uuidString(*transform->parent)) : Json(nullptr)}});
        }
        if (const auto& asset = record.meshAsset) {
            components.push_back({{"type", world::meshSchema.id}, {"version", world::meshSchema.version},
                                  {"asset", core::uuidString(*asset)}});
            if (record.finish) {
                components.back()["finish"] = finishNames.at(static_cast<std::size_t>(*record.finish));
            }
        }
        if (const auto& box = record.boxCollider) {
            components.push_back({{"type", world::boxColliderSchema.id}, {"version", world::boxColliderSchema.version},
                                  {"halfExtents", *box}});
        }
        if (const auto& body = record.rigidBody) {
            components.push_back({{"type", world::rigidBodySchema.id}, {"version", world::rigidBodySchema.version},
                                  {"motion", motionNames.at(static_cast<std::size_t>(body->motion))},
                                  {"massKg", body->massKg}, {"friction", body->friction},
                                  {"restitution", body->restitution}, {"continuous", body->continuous}});
        }
        if (const auto& segment = record.segment) {
            components.push_back({{"type", world::destructibleSegmentSchema.id},
                                  {"version", world::destructibleSegmentSchema.version},
                                  {"health", segment->health}, {"debrisCount", segment->debrisCount}});
        }
        if (const auto& name = record.name) {
            components.push_back({{"type", world::nameSchema.id}, {"version", world::nameSchema.version}, {"name", *name}});
        }
        entities.push_back({{"id", core::uuidString(record.id)}, {"components", std::move(components)}});
    }
    return entities;
}

void validatePrefabHierarchy(const std::vector<EntityRecord>& records)
{
    std::size_t rootCount = 0;
    for (const auto& record : records) {
        if (!record.transform) {
            throw std::runtime_error{"Prefab entity requires a Transform"};
        }
        if (!record.transform->parent) {
            ++rootCount;
        }
    }
    if (rootCount != 1) {
        throw std::runtime_error{"Prefab requires exactly one root entity"};
    }
}

struct Document {
    core::Uuid id;
    std::vector<EntityRecord> records;
    world::Lighting lighting;
};

Document readDocument(const std::filesystem::path& path, const DocumentSchema& schema)
{
    const auto bytes = core::readBoundedFile(path, 1, maxSceneBytes);
    if (!bytes) {
        throw std::runtime_error{"Cannot read " + std::string{schema.name} + " file or its size is outside the limit"};
    }
    const auto document = parseDocument(*bytes, schema.name);
    world::Lighting light;
    if (schema.supportsLighting && document.contains("lighting")) {
        requireFields(document, {"schemaVersion", schema.idField, "entities", "lighting"}, "the scene document");
        const auto& values = document.at("lighting");
        requireFields(values, {"azimuthDegrees", "elevationDegrees", "intensity", "ambient", "exposure"},
                      "scene lighting");
        light = {readFloat(values.at("azimuthDegrees")), readFloat(values.at("elevationDegrees")),
                 readFloat(values.at("intensity")), readFloat(values.at("ambient")), readFloat(values.at("exposure"))};
    } else {
        requireFields(document, {"schemaVersion", schema.idField, "entities"},
                      "the " + std::string{schema.name} + " document");
    }
    const auto& version = document.at("schemaVersion");
    if (!version.is_number_unsigned() || version != schema.version) {
        throw std::runtime_error{"Unsupported " + std::string{schema.name} + " schema version"};
    }
    const auto id = readUuid(document.at(schema.idField));
    return {id, readEntities(document.at("entities")), light};
}

void writeDocument(std::ostream& output, const core::Uuid& id, const std::vector<EntityRecord>& records,
                   const DocumentSchema& schema, world::Lighting light = {})
{
    if (id == core::Uuid{}) {
        throw std::runtime_error{std::string{schema.name} + " UUID must be nonzero"};
    }
    Json document{{"schemaVersion", schema.version}, {schema.idField, core::uuidString(id)},
                  {"entities", writeEntities(records)}};
    if (schema.supportsLighting && light != world::Lighting{}) {
        document["lighting"] = {{"azimuthDegrees", light.azimuthDegrees}, {"elevationDegrees", light.elevationDegrees},
                                {"intensity", light.intensity}, {"ambient", light.ambient}, {"exposure", light.exposure}};
    }
    const auto text = document.dump(2) + '\n';
    if (text.size() > maxSceneBytes) {
        throw std::runtime_error{std::string{schema.name} + " JSON exceeds the byte limit"};
    }
    if (!output.write(text.data(), static_cast<std::streamsize>(text.size()))) {
        throw std::runtime_error{"Cannot write " + std::string{schema.name} + " JSON"};
    }
}

} // namespace

LoadedScene loadScene(const std::filesystem::path& path)
{
    auto [id, records, lighting] = readDocument(path, sceneSchema);
    return {id, makeWorld(records, lighting)};
}

void saveScene(std::ostream& output, const core::Uuid& id, const world::World& world)
{
    writeDocument(output, id, readWorldEntities(world), sceneSchema, world.lighting());
}

LoadedPrefab loadPrefab(const std::filesystem::path& path)
{
    const auto prefab = readDocument(path, prefabSchema);
    validatePrefabHierarchy(prefab.records);
    return {prefab.id, makeWorld(prefab.records)};
}

void savePrefab(std::ostream& output, const core::Uuid& id, const world::World& world)
{
    const auto records = readWorldEntities(world);
    validatePrefabHierarchy(records);
    writeDocument(output, id, records, prefabSchema);
}

} // namespace kinetik::serialization
