// SPDX-License-Identifier: GPL-3.0-only
#include "OkrugaHome.h"
#include "OkrugaConfig.h"

#include <QApplication>
#include <QBitmap>
#include <QCryptographicHash>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRegion>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScrollArea>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>
#include <optional>
#include <utility>

#include "Application.h"
#include "BuildConfig.h"
#include "InstanceList.h"
#include "InstanceTask.h"
#include "LaunchMode.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "minecraft/auth/AccountList.h"
#include "minecraft/launch/MinecraftTarget.h"
#include "net/ChecksumValidator.h"
#include "net/Download.h"
#include "settings/INISettingsObject.h"

namespace {
constexpr auto managedType = "okruga";
constexpr auto managedId = "okruga-server";

struct Mod {
    QString name;
    QString version;
    QString release;
};

struct Pack {
    int revision;
    QString game;
    QString server;
    QString loader;
    QString loaderVersion;
    QList<Mod> mods;
    QJsonObject json;

    QString identity() const
    {
        auto contents = json;
        contents.remove("server");
        return QString::fromLatin1(
            QCryptographicHash::hash(QJsonDocument(contents).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
    }
};

const QHash<QString, QString> loaderComponents{
    { "fabric", "net.fabricmc.fabric-loader" },
    { "quilt", "org.quiltmc.quilt-loader" },
    { "forge", "net.minecraftforge" },
    { "neoforge", "net.neoforged" },
};

std::optional<Pack> readPack(const QByteArray& data)
{
    if (data.size() > 256 * 1024)
        return {};
    const auto object = QJsonDocument::fromJson(data).object();
    const auto loader = object["loader"].toObject();
    Pack pack{ object["revision"].toInt(),
               object["minecraft"].toString(),
               object["server"].toString().trimmed(),
               loader["type"].toString(),
               loader["version"].toString(),
               {},
               object };
    const QRegularExpression versionPattern(R"(^[A-Za-z0-9][A-Za-z0-9._+\-]{0,79}$)");
    const QRegularExpression addressPattern(R"(^(?:[A-Za-z0-9][A-Za-z0-9.-]*|\[[0-9a-fA-F:]+\])(?::[0-9]{1,5})?$)");
    if (pack.revision < 1 || !versionPattern.match(pack.game).hasMatch() || !object["mods"].isArray() ||
        (object.contains("server") && !object["server"].isString()) ||
        (!pack.server.isEmpty() && !addressPattern.match(pack.server).hasMatch()) ||
        (object.contains("loader") && (!loaderComponents.contains(pack.loader) || !versionPattern.match(pack.loaderVersion).hasMatch()))) {
        return {};
    }
    if (pack.server.contains(':') && !pack.server.endsWith(']')) {
        const auto port = pack.server.section(':', -1).toUInt();
        if (port == 0 || port > 65535)
            return {};
    }
    const auto mods = object["mods"].toArray();
    if (mods.size() > 100 || (!mods.isEmpty() && pack.loader.isEmpty()))
        return {};
    const QRegularExpression idPattern(R"(^[A-Za-z0-9]{1,32}$)");
    QSet<QString> versions;
    QSet<QString> names;
    for (const auto& item : mods) {
        const auto name = item.toObject()["name"].toString().trimmed();
        const auto version = item.toObject()["versionId"].toString();
        const auto release = item.toObject()["release"].toString().trimmed();
        if (name.isEmpty() || name.size() > 120 || !idPattern.match(version).hasMatch() || release.size() > 80 ||
            versions.contains(version) || names.contains(name.toCaseFolded()))
            return {};
        versions.insert(version);
        names.insert(name.toCaseFolded());
        pack.mods.append({ name, version, release.isEmpty() ? version : release });
    }
    return pack;
}

QByteArray readSmallFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.read(256 * 1024 + 1) : QByteArray();
}

QString serverAddress(const Pack& pack)
{
    return pack.server.isEmpty() ? QStringLiteral(OKRUGA_SERVER) : pack.server;
}

class Panorama final : public QWidget {
   public:
    using QWidget::QWidget;

   protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath shape;
        shape.addRoundedRect(QRectF(rect()), 23, 23);
        painter.setClipPath(shape);
        const QPointF center(width() * .76, height() * .5);
        QRadialGradient light(center, width() * .54);
        light.setColorAt(0, QColor("#654121"));
        light.setColorAt(.47, QColor("#32251a"));
        light.setColorAt(1, QColor("#171512"));
        painter.fillRect(rect(), light);
        for (int i = 1; i <= 4; ++i) {
            painter.setPen(QPen(QColor(237, 175, 89, 16 + i * 5), 1));
            painter.drawEllipse(center, width() * (.14 + i * .085), height() * (.37 + i * .15));
        }
        QLinearGradient shade(0, 0, width(), height() * .25);
        shade.setColorAt(0, QColor(15, 13, 12, 228));
        shade.setColorAt(.45, QColor(15, 13, 12, 125));
        shade.setColorAt(1, QColor(15, 13, 12, 0));
        painter.fillRect(rect(), shade);

        if (logoBounds.isEmpty())
            return;
        const qreal dpr = devicePixelRatioF();
        const qreal available = qMin(width() * .42, height() * .94) * dpr;
        const auto scale = qMax(1., std::floor(available / qMax(logoBounds.width(), logoBounds.height())));
        const QSizeF size(logoBounds.width() * scale / dpr, logoBounds.height() * scale / dpr);
        const QPointF pos(std::round((center.x() - size.width() / 2) * dpr) / dpr,
                          std::round((center.y() - size.height() / 2) * dpr) / dpr);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
        painter.drawPixmap(QRectF(pos, size), sun, QRectF(logoBounds));
    }

   private:
    const QPixmap sun{ ":/okruga/sun.png" };
    const QRect logoBounds = QRegion(sun.mask()).boundingRect();
};

class CreateServerInstance final : public InstanceTask {
   public:
    CreateServerInstance(Pack pack, QStringList paths, QString previousGame)
        : pack(std::move(pack)), paths(std::move(paths)), previousGame(std::move(previousGame))
    {
        setName(QStringLiteral("Округа %1").arg(this->pack.revision));
        setIcon("default");
    }

   protected:
    void executeTask() override
    {
        auto instance = std::make_unique<MinecraftInstance>(
            m_globalSettings, std::make_unique<INISettingsObject>(m_stagingPath + "/instance.cfg"), m_stagingPath);
        instance->setName(QStringLiteral("Округа"));
        instance->setManagedPack(managedType, managedId, managedId, pack.identity(), QString::number(pack.revision));
        const auto profile = instance->getPackProfile();
        profile->buildingFromScratch();
        profile->setComponentVersion("net.minecraft", pack.game, true);
        if (!pack.loader.isEmpty())
            profile->setComponentVersion(loaderComponents.value(pack.loader), pack.loaderVersion);
        profile->saveNow();

        const QDir game(instance->gameRoot());
        if (!QDir().mkpath(game.filePath("mods"))) {
            emitFailed(QObject::tr("Не удалось создать папку сборки."));
            return;
        }
        if (!previousGame.isEmpty()) {
            const auto options = QDir(previousGame).filePath("options.txt");
            if (QFile::exists(options) && !QFile::copy(options, game.filePath("options.txt"))) {
                emitFailed(QObject::tr("Не удалось перенести настройки Minecraft."));
                return;
            }
        }
        for (const auto& path : paths) {
            if (!QFile::copy(path, game.filePath("mods/" + QFileInfo(path).fileName()))) {
                emitFailed(QObject::tr("Не удалось установить %1.").arg(QFileInfo(path).fileName()));
                return;
            }
        }
        QSaveFile spec(m_stagingPath + "/okruga-pack.json");
        const auto contents = QJsonDocument(pack.json).toJson();
        if (!spec.open(QIODevice::WriteOnly) || spec.write(contents) != contents.size() || !spec.commit()) {
            emitFailed(QObject::tr("Не удалось сохранить версию сборки."));
            return;
        }
        instance.reset();
        emitSucceeded();
    }

   private:
    Pack pack;
    QStringList paths;
    QString previousGame;
};
}  // namespace

struct OkrugaHome::State {
    explicit State(OkrugaHome* home) : home(home) {}
    OkrugaHome* home;
    QLabel* gameLabel = nullptr;
    QLabel* subtitle = nullptr;
    QLabel* modCount = nullptr;
    QLabel* status = nullptr;
    QWidget* modRows = nullptr;
    QProgressBar* progress = nullptr;
    QPushButton* play = nullptr;
    QPushButton* account = nullptr;
    QPushButton* cancel = nullptr;
    std::optional<Pack> pack;
    std::unique_ptr<QTemporaryDir> staging;
    Net::Download::Ptr request;
    unique_qobject_ptr<Task> creation;
    QPointer<Task> activeGameTask;
    QStringList files;
    QHash<QString, QString> selectedProjects;
    QList<QJsonObject> requiredDependencies;
    bool busy = false;
    bool cancelled = false;
    int next = 0;

    void chooseAccount() { home->openAccounts(account->mapToGlobal(QPoint(0, account->height()))); }

    QString cachePath() const { return QDir(APPLICATION->dataRoot()).filePath("okruga-latest.json"); }

    BaseInstance* installed(bool exact = true) const
    {
        auto* instances = APPLICATION->instances();
        BaseInstance* latest = nullptr;
        for (int i = 0; i < instances->count(); ++i) {
            auto* instance = instances->at(i);
            if (instance->getManagedPackType() != managedType || instance->getManagedPackID() != managedId)
                continue;
            if (exact && pack && instance->getManagedPackVersionID() == pack->identity())
                return instance;
            if (!exact && (!latest || instance->getManagedPackVersionName().toInt() > latest->getManagedPackVersionName().toInt()))
                latest = instance;
        }
        return latest;
    }

    void showPack()
    {
        if (!pack)
            return;
        gameLabel->setText(tr("Minecraft Java %1").arg(pack->game));
        subtitle->setText(serverAddress(*pack).isEmpty() ? tr("Сборка сервера · адрес ещё не задан") : tr("Официальная сборка сервера"));
        modCount->setText(QString::number(pack->mods.size()));
        auto* rows = modRows->layout();
        while (auto* item = rows->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        if (pack->mods.isEmpty()) {
            auto* empty = new QLabel(tr("Можно играть с обычным Minecraft."), modRows);
            empty->setObjectName("muted");
            rows->addWidget(empty);
            return;
        }
        const bool ready = installed();
        for (const auto& mod : pack->mods) {
            auto* row = new QLabel(tr("%1   ·   %2   ·   %3").arg(mod.name, mod.release, ready ? tr("Установлен") : tr("Нужно установить")),
                                   modRows);
            row->setTextFormat(Qt::PlainText);
            rows->addWidget(row);
        }
    }

    void setBusy(const QString& message)
    {
        busy = true;
        cancelled = false;
        play->setEnabled(false);
        cancel->show();
        progress->setRange(0, 0);
        progress->show();
        status->setText(message);
    }

    void finish(const QString& message)
    {
        busy = false;
        play->setEnabled(true);
        cancel->hide();
        progress->hide();
        staging.reset();
        status->setText(message);
    }

    void watch(Task* task)
    {
        QObject::connect(task, &Task::progress, home, [this](qint64 current, qint64 total) {
            progress->setRange(0, total > 0 ? 100 : 0);
            if (total > 0)
                progress->setValue(int(100.0 * current / total));
        });
    }

    void bytes(const QUrl& url, std::function<void(const QByteArray&, bool)> done)
    {
        auto [task, sink] = Net::Download::makeByteArray(url);
        request = task;
        request->setNetwork(APPLICATION->network());
        QObject::connect(request.get(), &Task::finished, home, [this, sink, done = std::move(done)] {
            const auto completed = std::exchange(request, Net::Download::Ptr{});
            done(*sink, completed->wasSuccessful());
        });
        request->start();
    }

    void start()
    {
        if (busy)
            return;
        if (!APPLICATION->accounts()->defaultAccount()) {
            chooseAccount();
            if (!APPLICATION->accounts()->defaultAccount())
                return;
        }
        setBusy(tr("Проверяем сборку…"));
        const QUrl url(qEnvironmentVariable("OLAUNCHER_PACK_URL", QStringLiteral(OKRUGA_PACK_URL)));
        if (url.isEmpty()) {
            const auto localPath = QDir(APPLICATION->dataRoot()).filePath("okruga.json");
            if (QFile::exists(localPath)) {
                auto local = readPack(readSmallFile(localPath));
                if (!local) {
                    finish(tr("Проверьте локальный файл okruga.json."));
                    return;
                }
                pack = std::move(local);
                showPack();
            }
            offer();
            return;
        }
        if (url.scheme() != "https" || url.host().isEmpty()) {
            finish(tr("Адрес списка сборки должен начинаться с HTTPS."));
            return;
        }
        bytes(url, [this](const QByteArray& contents, bool ok) {
            if (cancelled) {
                finish(tr("Проверка отменена."));
                return;
            }
            if (!ok) {
                if (!pack || !installed()) {
                    finish(tr("Список сборки недоступен. Проверьте интернет и попробуйте снова."));
                    return;
                }
                launch(installed(), tr("Используем проверенную сборку из кеша."));
                return;
            }
            auto remote = readPack(contents);
            if (!remote || (pack && (remote->revision < pack->revision ||
                                     (remote->revision == pack->revision && remote->identity() != pack->identity())))) {
                finish(tr("Опубликован некорректный список сборки. Сообщите администратору."));
                return;
            }
            pack = std::move(remote);
            QSaveFile cache(cachePath());
            if (!cache.open(QIODevice::WriteOnly) || cache.write(contents) != contents.size() || !cache.commit()) {
                finish(tr("Не удалось сохранить список сборки на диск."));
                return;
            }
            showPack();
            offer();
        });
    }

    void offer()
    {
        if (!pack) {
            finish(tr("Список сборки повреждён."));
            return;
        }
        if (auto* instance = installed()) {
            launch(instance);
            return;
        }

        auto* previous = installed(false);
        if (previous && previous->isRunning()) {
            finish(tr("Закройте Minecraft перед обновлением сборки."));
            return;
        }
        const auto bundled = readPack(readSmallFile(":/okruga/pack.json"));
        if (previous || !pack->mods.isEmpty() || !bundled || pack->identity() != bundled->identity()) {
            const auto old = previous ? readPack(readSmallFile(previous->instanceRoot() + "/okruga-pack.json")) : std::nullopt;
            QHash<QString, QString> before;
            if (old) {
                for (const auto& mod : old->mods)
                    before.insert(mod.name, mod.version);
            }
            QStringList changes;
            if (!old || old->game != pack->game)
                changes << tr("Minecraft Java %1").arg(pack->game);
            if (!pack->loader.isEmpty() && (!old || old->loader != pack->loader || old->loaderVersion != pack->loaderVersion))
                changes << tr("Загрузчик %1 %2").arg(pack->loader, pack->loaderVersion);
            if (old && !old->loader.isEmpty() && pack->loader.isEmpty())
                changes << tr("Удалить загрузчик %1").arg(old->loader);
            for (const auto& mod : pack->mods) {
                if (!before.contains(mod.name))
                    changes << tr("Добавить %1").arg(mod.name);
                else if (before.value(mod.name) != mod.version)
                    changes << tr("Обновить %1").arg(mod.name);
                before.remove(mod.name);
            }
            auto removed = before.keys();
            removed.sort();
            for (const auto& mod : removed)
                changes << tr("Удалить %1").arg(mod);
            QMessageBox prompt(home);
            prompt.setWindowTitle(tr("Обновление сборки"));
            prompt.setText(tr("Подготовить сборку «Округа» %1?").arg(pack->revision));
            prompt.setTextFormat(Qt::PlainText);
            if (changes.size() > 8) {
                prompt.setInformativeText(tr("Изменений в сборке: %1. Полный список доступен в подробностях.").arg(changes.size()));
                prompt.setDetailedText(changes.join('\n'));
            } else {
                prompt.setInformativeText(changes.isEmpty() ? tr("Обновление списка сборки.") : changes.join('\n'));
            }
            auto* install = prompt.addButton(tr("Установить и играть"), QMessageBox::AcceptRole);
            auto* dismiss = prompt.addButton(tr("Отмена"), QMessageBox::RejectRole);
            prompt.setDefaultButton(dismiss);
            prompt.exec();
            if (prompt.clickedButton() != install) {
                finish(tr("Установка отменена."));
                return;
            }
        }

        next = 0;
        files.clear();
        selectedProjects.clear();
        requiredDependencies.clear();
        staging = std::make_unique<QTemporaryDir>();
        if (!staging->isValid()) {
            finish(tr("Не удалось подготовить временную папку."));
            return;
        }
        downloadNext();
    }

    void downloadNext()
    {
        if (cancelled) {
            finish(tr("Установка отменена."));
            return;
        }
        if (next == pack->mods.size()) {
            for (const auto& dep : requiredDependencies) {
                const auto project = dep["project_id"].toString();
                const auto version = dep["version_id"].toString();
                if ((!project.isEmpty() && !selectedProjects.contains(project)) ||
                    (!project.isEmpty() && !version.isEmpty() && selectedProjects.value(project) != version) ||
                    (!version.isEmpty() && !selectedProjects.values().contains(version)) || (project.isEmpty() && version.isEmpty())) {
                    finish(tr("В списке сборки отсутствует обязательная зависимость Modrinth."));
                    return;
                }
            }
            createInstance();
            return;
        }
        const auto mod = pack->mods.at(next);
        status->setText(tr("Проверяем %1 · %2 из %3").arg(mod.name).arg(next + 1).arg(pack->mods.size()));
        progress->setRange(0, 0);
        bytes(QUrl(QString("%1/version/%2").arg(BuildConfig.MODRINTH_PROD_URL, mod.version)),
              [this, mod](const QByteArray& contents, bool ok) {
                  if (cancelled) {
                      finish(tr("Установка отменена."));
                      return;
                  }
                  const auto info = QJsonDocument::fromJson(contents).object();
                  const auto project = info["project_id"].toString();
                  if (!ok || info["id"].toString() != mod.version || project.isEmpty() || selectedProjects.contains(project) ||
                      !info["game_versions"].toArray().contains(pack->game) || !info["loaders"].toArray().contains(pack->loader)) {
                      finish(tr("Версия %1 недоступна или несовместима со сборкой.").arg(mod.name));
                      return;
                  }
                  selectedProjects.insert(project, mod.version);
                  for (const auto& dep : info["dependencies"].toArray()) {
                      if (dep.toObject()["dependency_type"].toString() == "required")
                          requiredDependencies.append(dep.toObject());
                  }
                  const auto choices = info["files"].toArray();
                  auto file = choices.size() == 1 ? choices.first().toObject() : QJsonObject();
                  for (const auto& choice : choices) {
                      if (choice.toObject()["primary"].toBool()) {
                          file = choice.toObject();
                          break;
                      }
                  }
                  const auto filename = file["filename"].toString();
                  const auto hash = file["hashes"].toObject()["sha512"].toString().toLatin1().toLower();
                  const QUrl url(file["url"].toString());
                  static const QRegularExpression jar(R"(^[^/\\:*?"<>|\x00-\x1f]+\.jar$)", QRegularExpression::CaseInsensitiveOption);
                  if (!jar.match(filename).hasMatch() || hash.size() != 128 || QByteArray::fromHex(hash).toHex() != hash ||
                      url.scheme() != "https" || url.host() != "cdn.modrinth.com") {
                      finish(tr("Modrinth не предоставил корректный файл для %1.").arg(mod.name));
                      return;
                  }
                  downloadJar(url, filename, hash, mod.name);
              });
    }

    void downloadJar(const QUrl& url, const QString& filename, const QByteArray& hash, const QString& name)
    {
        const auto path = QDir(staging->path()).filePath(QString("%1-%2").arg(next + 1).arg(filename));
        status->setText(tr("Загружаем %1 · %2 из %3").arg(name).arg(next + 1).arg(pack->mods.size()));
        request = Net::Download::makeFile(url, path);
        request->setNetwork(APPLICATION->network());
        request->addValidator(new Net::ChecksumValidator(QCryptographicHash::Sha512, QByteArray::fromHex(hash)));
        watch(request.get());
        QObject::connect(request.get(), &Task::finished, home, [this, path, name] {
            const auto completed = std::exchange(request, Net::Download::Ptr{});
            if (cancelled || !completed->wasSuccessful()) {
                finish(cancelled ? tr("Установка отменена.") : tr("Не удалось загрузить или проверить %1.").arg(name));
                return;
            }
            files.append(path);
            ++next;
            QTimer::singleShot(0, home, [this] { downloadNext(); });
        });
        request->start();
    }

    void createInstance()
    {
        status->setText(tr("Подготавливаем профиль «Округа»…"));
        cancel->hide();
        auto* previous = installed(false);
        creation.reset(APPLICATION->instances()->wrapInstanceTask(
            new CreateServerInstance(*pack, files, previous ? previous->gameRoot() : QString())));
        QObject::connect(creation.get(), &Task::finished, home, [this] {
            QTimer::singleShot(0, home, [this] {
                const auto success = creation->wasSuccessful();
                const auto reason = creation->failReason();
                creation.reset();
                if (!success) {
                    finish(reason);
                    return;
                }
                APPLICATION->instances()->loadList();
                showPack();
                if (auto* instance = installed())
                    launch(instance);
                else
                    finish(tr("Готовый профиль не найден. Повторите запуск."));
            });
        });
        creation->start();
    }

    void launch(BaseInstance* instance, const QString& note = {})
    {
        const auto address = serverAddress(*pack);
        auto target = address.isEmpty() ? nullptr : std::make_shared<MinecraftTarget>(MinecraftTarget::parse(address, false));
        if (target && target->address.isEmpty()) {
            finish(tr("Не удалось прочитать адрес сервера из списка сборки."));
            return;
        }
        const auto started =
            APPLICATION->launch(instance, LaunchMode::Normal, target, nullptr, {}, [this, guard = QPointer<OkrugaHome>(home)](Task* task) {
                if (!guard)
                    return false;
                setBusy(tr("Подготавливаем Minecraft и Java…"));
                cancel->hide();
                activeGameTask = task;
                watch(task);
                QObject::connect(task, &Task::finished, home, [this, task] {
                    if (activeGameTask != task)
                        return;
                    activeGameTask.clear();
                    finish(task->wasSuccessful() ? tr("Minecraft запускается…") : task->failReason());
                });
                return true;
            });
        finish(started ? (note.isEmpty() ? tr("Minecraft запускается…") : note) : tr("Не удалось запустить профиль. Попробуйте снова."));
    }
};

OkrugaHome::OkrugaHome(QWidget* parent) : QWidget(parent), state(std::make_unique<State>(this))
{
    setObjectName("okrugaHome");
    setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(28, 20, 28, 23);
    layout->setSpacing(16);

    auto* header = new QHBoxLayout;
    auto* brand = new QLabel(QStringLiteral("Okruga Launcher"), this);
    brand->setObjectName("wordmark");
    header->addWidget(brand);
    header->addStretch();
    state->account = new QPushButton(this);
    state->account->setAccessibleName(tr("Выбрать аккаунт Minecraft"));
    auto* settings = new QPushButton(tr("Настройки"), this);
    auto* settingsMenu = new QMenu(settings);
    settingsMenu->addAction(tr("Профили игры"), this, [this] { openProfiles(); });
    settingsMenu->addAction(tr("Настройки лаунчера"), this, [this] { openSettings(); });
    settings->setMenu(settingsMenu);
    header->addWidget(state->account);
    header->addWidget(settings);
    layout->addLayout(header);

    auto* hero = new Panorama(this);
    hero->setMinimumHeight(232);
    hero->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* heroLayout = new QVBoxLayout(hero);
    heroLayout->setContentsMargins(30, 22, 30, 25);
    heroLayout->setSpacing(5);
    heroLayout->addStretch();
    state->gameLabel = new QLabel(hero);
    state->gameLabel->setObjectName("gameLabel");
    heroLayout->addWidget(state->gameLabel);
    auto* title = new QLabel(tr("Округа"), hero);
    title->setObjectName("heroTitle");
    heroLayout->addWidget(title);
    state->subtitle = new QLabel(hero);
    state->subtitle->setObjectName("subtitle");
    heroLayout->addWidget(state->subtitle);
    heroLayout->addSpacing(10);
    state->play = new QPushButton(tr("▶   Играть"), hero);
    state->play->setObjectName("primary");
    state->play->setAccessibleName(tr("Играть"));
    state->play->setMinimumWidth(154);
    heroLayout->addWidget(state->play, 0, Qt::AlignLeft);
    layout->addWidget(hero, 2);

    auto* panel = new QWidget(this);
    panel->setObjectName("modPanel");
    panel->setAttribute(Qt::WA_StyledBackground);
    auto* panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(20, 14, 20, 14);
    auto* panelHeader = new QHBoxLayout;
    auto* heading = new QLabel(tr("Обязательные моды"), panel);
    heading->setObjectName("panelTitle");
    panelHeader->addWidget(heading);
    panelHeader->addStretch();
    state->modCount = new QLabel(panel);
    state->modCount->setObjectName("modCount");
    panelHeader->addWidget(state->modCount);
    panelLayout->addLayout(panelHeader);
    auto* scroll = new QScrollArea(panel);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setMinimumHeight(37);
    state->modRows = new QWidget(scroll);
    state->modRows->setObjectName("modRows");
    auto* rows = new QVBoxLayout(state->modRows);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setAlignment(Qt::AlignTop);
    scroll->setWidget(state->modRows);
    panelLayout->addWidget(scroll);
    layout->addWidget(panel, 1);

    auto* footer = new QHBoxLayout;
    state->status = new QLabel(this);
    state->status->setObjectName("muted");
    state->status->setWordWrap(true);
    footer->addWidget(state->status, 1);
    state->cancel = new QPushButton(tr("Отмена"), this);
    state->cancel->hide();
    footer->addWidget(state->cancel);
    layout->addLayout(footer);
    state->progress = new QProgressBar(this);
    state->progress->setTextVisible(false);
    state->progress->setFixedHeight(5);
    state->progress->hide();
    layout->addWidget(state->progress);

    connect(state->account, &QPushButton::clicked, this, [this] { state->chooseAccount(); });
    connect(state->play, &QPushButton::clicked, this, [this] { state->start(); });
    connect(state->cancel, &QPushButton::clicked, this, [this] {
        state->cancelled = true;
        if (const auto active = state->request)
            active->abort();
    });
    state->pack = readPack(readSmallFile(state->cachePath()));
    if (!state->pack)
        state->pack = readPack(readSmallFile(":/okruga/pack.json"));
    state->showPack();
    updateAccount();
    updateTheme();
}

OkrugaHome::~OkrugaHome() = default;

void OkrugaHome::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::ApplicationPaletteChange)
        updateTheme();
}

void OkrugaHome::updateAccount()
{
    const auto account = APPLICATION->accounts()->defaultAccount();
    state->account->setText(account ? account->nameWithType() : tr("Войти в аккаунт"));
    state->status->setText(state->busy ? state->status->text() : account ? QString() : tr("Выберите аккаунт, чтобы начать игру."));
}

void OkrugaHome::updateTheme()
{
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    setStyleSheet(QString(R"(
        #okrugaHome { background: %1; color: %2; }
        QLabel { color: %2; background: transparent; }
        #wordmark { font-weight: 700; font-size: 14px; color: %3; }
        #modPanel, #modRows, QScrollArea { background: %4; }
        #modPanel { border: 1px solid %5; border-radius: 14px; }
        #panelTitle { font-size: 17px; font-weight: 650; }
        #muted { color: %3; }
        #modCount { color: %3; min-width: 22px; }
        #heroTitle { color: #fff9ed; font-size: 57px; font-weight: 750; }
        #gameLabel { color: #f7d291; font-size: 14px; font-weight: 650; }
        #subtitle { color: #e0ebe8; font-size: 14px; }
        QPushButton { background: %4; color: %2; border: 1px solid %5; border-radius: 8px; padding: 8px 13px; }
        QPushButton:hover { background: %6; }
        QPushButton:focus { border-color: %7; }
        QPushButton#primary { background: #f6cc81; color: #23190d; border: 1px solid #f6cc81; border-radius: 9px;
                             padding: 10px 19px; font-size: 16px; font-weight: 700; }
        QPushButton#primary:hover { background: #ffdda0; }
        QPushButton#primary:focus { border: 2px solid white; padding: 9px 18px; }
        QPushButton#primary:disabled { background: #a99a7e; color: #22201b; border-color: #a99a7e; }
        QProgressBar { border: none; background: %5; border-radius: 2px; }
        QProgressBar::chunk { background: %7; border-radius: 2px; }
    )")
                      .arg(dark ? "#12191c" : "#f2f5f4", dark ? "#edf4f1" : "#152422", dark ? "#a9bcb6" : "#4d6460",
                           dark ? "#192427" : "#ffffff", dark ? "#344649" : "#d4dfdc", dark ? "#253537" : "#e9f0ee",
                           dark ? "#e1b46b" : "#8b5b16"));
}
