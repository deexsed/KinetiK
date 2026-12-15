#include "lineup_document.hpp"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

void require(bool condition, const char* diagnostic)
{
    if (!condition) throw std::runtime_error{diagnostic};
}

QByteArray read(const QUrl& url)
{
    QFile file{url.toLocalFile()};
    require(file.open(QIODevice::ReadOnly), "Cannot read lineup");
    return file.readAll();
}

void addBody(StudioDocument& scene)
{
    require(scene.createEntity(false) && scene.setSelectedBoxCollider(1, 1, 1) &&
                scene.setSelectedRigidBody(scene.selectedId(), StudioDocument::DynamicBody, 1200, 0.75, 0, false),
            "Failed to create scene body");
}

void checkDocument(StudioDocument& scene, const QString& folder)
{
    QTemporaryDir workspace{folder + "/Состав матча XXXXXX"};
    require(workspace.isValid(), "Failed to create lineup workspace");
    const auto url = QUrl::fromLocalFile(workspace.filePath("Встречный бой.lineup.json"));
    LineupDocument draft;
    draft.reset(&scene);
    require(!draft.dirty() && draft.bodies().size() == 3 && draft.names().size() == 2 &&
                draft.current()["entity"].toString() == draft.bodies().front(), "Scene UUID assignment failed");
    draft.remove();
    require(!draft.dirty(), "Removed a vehicle below minimum roster size");
    draft.setField("name", QStringLiteral("Флагман <b>1</b>"));
    draft.setField("weapon.kind", QStringLiteral("pulse"));
    draft.setField("speed", 14);
    require(draft.role() == "Defender", "Defender role mismatch");
    draft.setField("speed", 15);
    require(draft.role() == "Scout", "Scout transition mismatch");
    draft.setField("weapon.kind", QStringLiteral("guard"));
    draft.setField("equipment.operation", QStringLiteral("add"));
    draft.setField("equipment.value", -12);
    draft.setField("skin.paint", QStringLiteral("#5577BC"));
    draft.setField("skin.trail", QStringLiteral("spark"));
    require(draft.dirty() && draft.role() == "Support", "Support role mismatch");
    const auto expected = draft.current();
    draft.add();
    require(draft.row() == 2 && draft.current()["entity"].toString() == draft.bodies().back(),
            "Add did not use free scene UUID");
    require(draft.save(url) && !draft.dirty() && draft.url() == url, "Failed to publish lineup");
    const auto snapshot = read(url);
    draft.setField("entity", draft.bodies().first());
    require(!draft.save(url) && draft.dirty() && !draft.message().isEmpty() && read(url) == snapshot,
            "Duplicate entity replaced a valid file");
    draft.remove();
    require(draft.row() == 1 && draft.names().size() == 2, "Removal did not update selection");
    require(!draft.open(QUrl{"https://example.invalid/remote.lineup.json"}) && draft.dirty() && draft.row() == 1,
            "Nonlocal load discarded work");
    QFile invalid{workspace.filePath("bad.lineup.json")};
    require(invalid.open(QIODevice::WriteOnly) && invalid.write("{") == 1, "Failed to write malformed data");
    invalid.close();
    require(!draft.open(QUrl::fromLocalFile(invalid.fileName())) && draft.row() == 1 && draft.dirty() &&
                draft.url() == url && read(url) == snapshot, "Malformed file broke active draft");
    require(draft.open(url) && !draft.dirty() && draft.row() == 0 && draft.names().size() == 3 &&
                draft.current() == expected && draft.save(url) && read(url) == snapshot, "Lineup roundtrip failed");
    draft.add();
    require(!draft.canAdd() && draft.names().size() == 3 && !draft.dirty(), "Added vehicle without a free body");

    StudioDocument other;
    const auto rejected = QUrl::fromLocalFile(workspace.filePath("не создан.lineup.json"));
    draft.reset(&other);
    require(!draft.assigned() && !draft.message().isEmpty() && draft.current()["entity"].toString().isEmpty() &&
                !draft.save(rejected) && !QFile::exists(rejected.toLocalFile()), "Empty scene exported a template UUID");
    addBody(other);
    draft.reset(&other);
    require(draft.current()["entity"].toString() == other.selectedId(), "Available body was not assigned");
    draft.select(1);
    require(!draft.assigned() && !draft.message().isEmpty() && draft.current()["entity"].toString().isEmpty() &&
                !draft.save(url) && read(url) == snapshot, "One-body scene exported a missing body");
    addBody(other);
    addBody(other);
    draft.reset(&other);
    require(draft.open(url) && !draft.assigned() && !draft.message().isEmpty() && !draft.save(url) &&
                read(url) == snapshot, "An unrelated scene was allowed to overwrite the lineup");
    for (int row = 0; row < 3; ++row) {
        draft.select(row);
        draft.setField("entity", draft.bodies().at(row));
    }
    require(draft.assigned() && draft.save(rejected) && draft.open(rejected) && draft.assigned(),
            "Reassigning all bodies did not restore export");
    const QString limit(32, u'Я');
    draft.setField("name", limit);
    require(draft.nameBytes() == 64 && draft.canSave() && draft.save(rejected), "Rejected a 64-byte Unicode name");
    const auto boundary = read(rejected);
    draft.setField("name", limit + "x");
    require(draft.nameBytes() == 65 && !draft.canSave() && draft.message().contains("UTF-8") &&
                !draft.save(rejected) && read(rejected) == boundary, "A 65-byte name was not caught before saving");
    draft.setField("name", limit);
    require(draft.canSave() && draft.message().isEmpty(), "Correcting the name did not restore export");

    for (int i = 3; i < 16; ++i) addBody(other);
    require(other.createEntity(false) && other.setSelectedBoxCollider(1, 1, 1) &&
                other.setSelectedRigidBody(other.selectedId(), StudioDocument::StaticBody, 1, 0.5, 0, false),
            "Cannot set up static background body");
    draft.reset(&other);
    for (int i = 0; i < 20; ++i) draft.add();
    require(draft.names().size() == 16 && draft.row() == 15 && draft.canSave() && draft.save(rejected),
            "Static background body consumed a snapshot slot");
    const auto full = read(rejected);
    for (const auto motion : {StudioDocument::KinematicBody, StudioDocument::DynamicBody}) {
        require(other.setSelectedRigidBody(other.selectedId(), motion, 1, 0.5, 0, false),
                "Cannot set up extra moving body");
        draft.reset(&other);
        require(!draft.canSave() && !draft.canAdd() && draft.message().contains("17") && !draft.save(rejected) &&
                    read(rejected) == full, "Unassigned moving body exceeded the network roster limit");
    }
}

void checkWindow(StudioDocument& scene, const QDir& sources, const QDir& output)
{
    qmlRegisterUncreatableType<StudioDocument>("KinetiK", 1, 0, "StudioDocument", "Owned by Studio");
    qmlRegisterType<LineupDocument>("KinetiK", 1, 0, "LineupDocument");
    qmlRegisterSingletonType(QUrl::fromLocalFile(sources.filePath("StudioTheme.qml")), "KinetiK.Studio", 1, 0, "StudioTheme");
    QQmlEngine engine;
    bool warned = false;
    QObject::connect(&engine, &QQmlEngine::warnings, &engine, [&] { warned = true; });
    QQmlComponent component{&engine, QUrl::fromLocalFile(sources.filePath("LineupEditor.qml"))};
    if (component.isError()) throw std::runtime_error{component.errorString().toStdString()};
    std::unique_ptr<QObject> root{component.createWithInitialProperties({{"scene", QVariant::fromValue(&scene)}})};
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    require(window && QMetaObject::invokeMethod(window, "begin") && QTest::qWaitForWindowExposed(window),
            "Lineup window did not open");
    auto* draft = window->findChild<LineupDocument*>("lineupDraft");
    const auto control = [&](const QString& name) {
        auto* item = window->findChild<QQuickItem*>(name);
        require(item && item->isVisible() && item->width() > 0, "Missing lineup control");
        return item;
    };
    const auto click = [&](QQuickItem* item) {
        const auto point = item->mapToScene(item->boundingRect().center()).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point);
        QCoreApplication::processEvents();
    };
    require(draft && draft->names().size() == 2, "Missing lineup document");
    const auto original = draft->names().first();
    draft->setField("name", QString(33, u'Ж'));
    require(!control("saveLineupAs")->isEnabled(), "Oversized UTF-8 name did not disable export");
    draft->setField("name", original);
    require(control("saveLineupAs")->isEnabled(), "Save stayed disabled after correcting name length");
    click(control("addLineupVehicle"));
    require(draft->row() == 2 && draft->names().size() == 3, "Add button did not create vehicle");
    click(control("lineupName"));
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(window, Qt::Key_X);
    require(draft->names().last() == "x", "Name edit did not reach document");
    click(control("removeLineupVehicle"));
    require(draft->row() == 1 && draft->names().size() == 2, "Remove button did not remove vehicle");
    require(control("lineupEntity")->property("displayText") == draft->bodies().at(1), "Wrong scene ID after removal");
    const auto speed = draft->current()["speed"].toInt();
    control("lineupSpeed")->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_Down);
    require(draft->current()["speed"].toInt() == speed - 1, "Speed edit did not reach the draft");
    require(window->grabWindow().save(output.filePath("lineup-default.png")), "Failed to capture default size");
    window->resize(720, 440);
    const auto fits = [&](QQuickItem* item) {
        return item->mapToScene(item->boundingRect().topRight()).x() <= window->width();
    };
    require(QTest::qWaitFor([&] {
                return window->width() == 720 && window->height() == 440 &&
                       fits(control("saveLineupAs")) && fits(control("lineupReach"));
            }),
            "Window did not reach compact layout");
    const auto frame = window->grabWindow();
    require(!frame.isNull() && frame.save(output.filePath("lineup.png")), "Lineup frame capture failed");
    require(scene.newScene(), "Could not clear scene");
    draft->reset(&scene);
    require(!control("saveLineupAs")->isEnabled() && !control("addLineupVehicle")->isEnabled(),
            "Empty scene did not disable save and add actions");
    require(scene.openScene(QUrl::fromLocalFile(sources.absoluteFilePath("../../tests/vehicle/fleet.scene.json"))),
            "Cannot open fleet scene");
    draft->reset(&scene);
    require(draft->bodies().size() == 2 && draft->current()["entity"] == "9d7417d0-9ce3-4793-83be-000000000001",
            "Fleet scene does not match assigned UUIDs");
    draft->setField("name", QStringLiteral("Лазурный"));
    draft->setField("weapon.power", 45);
    draft->setField("skin.paint", QStringLiteral("#367EDA"));
    draft->setField("speed", 12);
    draft->select(1);
    draft->setField("name", QStringLiteral("Янтарь"));
    draft->setField("skin.trail", QStringLiteral("dust"));
    const auto url = QUrl::fromLocalFile(output.filePath("Состав Studio.lineup.json"));
    require(draft->save(url) && draft->open(url) && draft->names() == QStringList{"Лазурный", "Янтарь"} &&
                draft->current()["weapon"].toMap()["power"] == 45, "Failed to export and reopen fleet lineup");
    require(!warned, "QML warning while editing lineup");
}

} // namespace

int main(int argc, char** argv) try
{
    QGuiApplication app{argc, argv};
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    const auto args = app.arguments();
    require(args.size() == 3 && QDir{}.mkpath(args[2]), "Expected source and output directories");
    StudioDocument scene;
    for (int i = 0; i < 3; ++i) addBody(scene);
    require(scene.createEntity(false), "Failed to create nonvehicle entity");
    checkDocument(scene, args[2]);
    checkWindow(scene, QDir{args[1]}, QDir{args[2]});
    std::cout << "Lineup editor and UTF-8 roundtrip passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
