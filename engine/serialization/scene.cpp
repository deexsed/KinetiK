#include <kinetik/serialization/scene.hpp>

#include <kinetik/core/file.hpp>
#include <kinetik/world/component_schema.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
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
constexpr unsigned sceneVersion = 1;
constexpr int maxJsonDepth = 16;

struct TransformRecord {
    world::LocalTransform local;
    std::optional<core::Uuid> parent;
};

struct EntityRecord {
    core::Uuid id;
    std::optional<TransformRecord> transform;
};

void requireFields(const Json& value, std::initializer_list<std::string_view> fields, std::string_view context)
{
    if (!value.is_object() || value.size() != fields.size() ||
        !std::ranges::all_of(fields, [&](std::string_view field) { return value.contains(field); })) {
        throw std::runtime_error{"Invalid fields in " + std::string{context}};
    }
}

Json parseDocument(const std::vector<std::byte>& bytes)
{
    if (std::ranges::contains(bytes, std::byte{0})) {
        throw std::runtime_error{"Scene JSON contains a NUL byte"};
    }
    std::vector<std::set<std::string>> objectKeys;
    const auto* first = reinterpret_cast<const char*>(bytes.data());
    try {
        return Json::parse(first, first + bytes.size(), [&](int depth, Json::parse_event_t event, Json& token) {
            if (depth > maxJsonDepth) {
                throw std::runtime_error{"Scene JSON nesting exceeds the depth limit"};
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
                    throw std::runtime_error{"Duplicate key in scene JSON"};
                }
                break;
            default:
                break;
            }
            return true;
        });
    } catch (const Json::exception&) {
        throw std::runtime_error{"Invalid UTF-8 JSON in scene"};
    }
}

core::Uuid readUuid(const Json& value)
{
    if (!value.is_string()) {
        throw std::runtime_error{"Scene UUID must be a string"};
    }
    return core::parseUuid(value.get_ref<const std::string&>());
}

template <std::size_t Count>
std::array<float, Count> readVector(const Json& input)
{
    if (!input.is_array() || input.size() != Count) {
        throw std::runtime_error{"Invalid scene transform vector length"};
    }
    std::array<float, Count> result{};
    constexpr auto maxFloat = static_cast<double>(std::numeric_limits<float>::max());
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto& item = input[i];
        if (!item.is_number()) {
            throw std::runtime_error{"Scene transform value must be a number"};
        }
        const auto number = item.get<double>();
        if (!std::isfinite(number) || number < -maxFloat || number > maxFloat) {
            throw std::runtime_error{"Scene transform number is out of float range"};
        }
        result[i] = static_cast<float>(number);
        if (result[i] == 0.0f && number != 0.0) {
            throw std::runtime_error{"Scene transform number is out of float range"};
        }
    }
    return result;
}

TransformRecord readTransform(const Json& component)
{
    requireFields(component, {"type", "version", "position", "rotation", "scale", "parent"}, "the scene component");
    const auto& type = component.at("type");
    const auto* schema = type.is_string() ? world::findComponentSchema(type.get_ref<const std::string&>()) : nullptr;
    if (!schema || schema->kind != world::ComponentKind::transform) {
        throw std::runtime_error{"Unknown scene component type"};
    }
    const auto& version = component.at("version");
    if (!version.is_number_unsigned() || version != schema->version) {
        throw std::runtime_error{"Unsupported scene component version"};
    }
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
        if (!components.is_array() || components.size() > 1) {
            throw std::runtime_error{"Invalid or duplicate scene component"};
        }
        EntityRecord record{readUuid(entity.at("id")), std::nullopt};
        if (!components.empty()) {
            record.transform = readTransform(components.front());
        }
        records.push_back(std::move(record));
    }
    return records;
}

std::unique_ptr<world::World> makeWorld(const std::vector<EntityRecord>& records)
{
    auto result = std::make_unique<world::World>();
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
            throw std::runtime_error{attached.error() == world::WorldError::parentCycle
                                         ? "Scene transform parent cycle"
                                         : "Invalid scene transform parent"};
        }
    }
    return result;
}

Json writeEntities(const world::World& source)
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
        EntityRecord record{id, std::nullopt};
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

    auto entities = Json::array();
    for (const auto& record : records) {
        auto components = Json::array();
        if (const auto& transform = record.transform) {
            components.push_back({{"type", world::transformSchema.id}, {"version", world::transformSchema.version},
                                  {"position", transform->local.position}, {"rotation", transform->local.rotation},
                                  {"scale", transform->local.scale},
                                  {"parent", transform->parent ? Json(core::uuidString(*transform->parent)) : Json(nullptr)}});
        }
        entities.push_back({{"id", core::uuidString(record.id)}, {"components", std::move(components)}});
    }
    return entities;
}

} // namespace

LoadedScene loadScene(const std::filesystem::path& path)
{
    const auto bytes = core::readBoundedFile(path, 1, maxSceneBytes);
    if (!bytes) {
        throw std::runtime_error{"Cannot read scene file or its size is outside the limit"};
    }
    const auto document = parseDocument(*bytes);
    requireFields(document, {"schemaVersion", "sceneId", "entities"}, "the scene document");
    const auto& version = document.at("schemaVersion");
    if (!version.is_number_unsigned() || version != sceneVersion) {
        throw std::runtime_error{"Unsupported scene schema version"};
    }
    const auto id = readUuid(document.at("sceneId"));
    return {id, makeWorld(readEntities(document.at("entities")))};
}

void saveScene(std::ostream& output, const core::Uuid& id, const world::World& world)
{
    if (id == core::Uuid{}) {
        throw std::runtime_error{"Scene UUID must be nonzero"};
    }
    const Json document{{"schemaVersion", sceneVersion}, {"sceneId", core::uuidString(id)},
                        {"entities", writeEntities(world)}};
    const auto text = document.dump(2) + '\n';
    if (text.size() > maxSceneBytes) {
        throw std::runtime_error{"Scene JSON exceeds the byte limit"};
    }
    if (!output.write(text.data(), static_cast<std::streamsize>(text.size()))) {
        throw std::runtime_error{"Cannot write scene JSON"};
    }
}

} // namespace kinetik::serialization
