#include "CliGrok.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>

namespace {

QString formatGrokEffortLabel(const QString &effort)
{
    const QString lower = effort.trimmed().toLower();
    if (lower == QLatin1String("xhigh")) {
        return QStringLiteral("XHigh");
    }
    if (lower.isEmpty()) {
        return {};
    }
    return lower.left(1).toUpper() + lower.mid(1);
}

QString formatGrokSlugLabel(const QString &slug)
{
    const QString clean = slug.trimmed();
    if (clean.isEmpty()) {
        return {};
    }
    const QStringList parts = clean.split(QLatin1Char('-'), Qt::SkipEmptyParts);
    QStringList formatted;
    formatted.reserve(parts.size());
    for (const QString &part : parts) {
        if (part.isEmpty()) {
            continue;
        }
        if (part.at(0).isLetter()) {
            formatted.append(part.left(1).toUpper() + part.mid(1));
        } else {
            formatted.append(part);
        }
    }
    return formatted.join(QLatin1Char(' '));
}

QString grokModelsCachePath()
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (base.isEmpty()) {
        base = QDir::homePath() + QStringLiteral("/.cache");
    }
    return base + QStringLiteral("/aicli/grok_models.json");
}

QList<CliGrok::ModelSpec> fallbackGrokModels()
{
    return {
        {QStringLiteral("grok-4.7"), QStringLiteral("Grok 4.7"), QStringLiteral("medium")},
        {QStringLiteral("grok-4.7"), QStringLiteral("Grok 4.7"), QStringLiteral("high")},
        {QStringLiteral("grok-4.6"), QStringLiteral("Grok 4.6"), QStringLiteral("medium")},
        {QStringLiteral("grok-4.6"), QStringLiteral("Grok 4.6"), QStringLiteral("high")},
        {QStringLiteral("grok-4.5"), QStringLiteral("Grok 4.5"), QStringLiteral("medium")},
        {QStringLiteral("grok-4.5"), QStringLiteral("Grok 4.5"), QStringLiteral("high")},
    };
}

QList<CliGrok::ModelSpec> loadCachedGrokModels()
{
    QFile f(grokModelsCachePath());
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
        return {};
    }
    QList<CliGrok::ModelSpec> out;
    for (const QJsonValue &val : doc.object().value(QStringLiteral("models")).toArray()) {
        const QJsonObject obj = val.toObject();
        CliGrok::ModelSpec spec;
        spec.slug = obj.value(QStringLiteral("slug")).toString().trimmed();
        spec.displayName = obj.value(QStringLiteral("displayName")).toString().trimmed();
        spec.reasoningEffort = obj.value(QStringLiteral("reasoningEffort")).toString().trimmed().toLower();
        if (!spec.slug.isEmpty()) {
            if (spec.displayName.isEmpty()) {
                spec.displayName = formatGrokSlugLabel(spec.slug);
            }
            out.append(std::move(spec));
        }
    }
    return out;
}

void saveCachedGrokModels(const QList<CliGrok::ModelSpec> &specs)
{
    if (specs.isEmpty()) {
        return;
    }
    const QString path = grokModelsCachePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        return;
    }
    QJsonArray arr;
    for (const CliGrok::ModelSpec &s : specs) {
        arr.append(QJsonObject{
            {QStringLiteral("slug"), s.slug},
            {QStringLiteral("displayName"), s.displayName},
            {QStringLiteral("reasoningEffort"), s.reasoningEffort},
        });
    }
    QJsonObject root;
    root.insert(QStringLiteral("models"), arr);
    f.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    f.commit();
}

// Never delete allocated CliGrok instances so any AbstractCli* handed to
// callers remains valid for the lifetime of the process.
QHash<QString, CliGrok *> &grokInstancePool()
{
    static QHash<QString, CliGrok *> pool;
    return pool;
}

QString grokPoolKey(const CliGrok::ModelSpec &spec)
{
    return spec.slug.trimmed().toLower()
           + QLatin1Char('|')
           + spec.reasoningEffort.trimmed().toLower();
}

struct PendingGrokRefreshListener {
    QPointer<QObject> guard;
    std::function<void(bool)> callback;
};

struct AsyncGrokRefreshState {
    bool inFlight = false;
    QList<PendingGrokRefreshListener> listeners;
};

AsyncGrokRefreshState &asyncGrokRefreshState()
{
    static AsyncGrokRefreshState state;
    return state;
}

} // namespace

CliGrok::CliGrok(QString modelSlug, QString displayName, QString reasoningEffort)
    : m_modelSlug(std::move(modelSlug))
    , m_displayName(std::move(displayName))
    , m_reasoningEffort(std::move(reasoningEffort))
{
}

QString CliGrok::getName() const
{
    if (m_modelSlug.isEmpty()) {
        return QStringLiteral("Grok");
    }
    const QString label = m_displayName.isEmpty() ? formatGrokSlugLabel(m_modelSlug) : m_displayName;
    if (!m_reasoningEffort.isEmpty()) {
        return QStringLiteral("Grok - %1 (%2)").arg(label, formatGrokEffortLabel(m_reasoningEffort));
    }
    return QStringLiteral("Grok - ") + label;
}

QString CliGrok::getDescription() const
{
    if (m_modelSlug.isEmpty()) {
        return QStringLiteral("xAI Grok Build CLI (supports image & image-to-video generation)");
    }
    const QString label = m_displayName.isEmpty() ? formatGrokSlugLabel(m_modelSlug) : m_displayName;
    if (!m_reasoningEffort.isEmpty()) {
        return QStringLiteral("xAI Grok Build CLI (%1, effort: %2)")
            .arg(label, formatGrokEffortLabel(m_reasoningEffort));
    }
    return QStringLiteral("xAI Grok Build CLI (%1)").arg(label);
}

QString CliGrok::getModel() const
{
    if (!m_modelSlug.isEmpty()) {
        const QString label = m_displayName.isEmpty() ? formatGrokSlugLabel(m_modelSlug) : m_displayName;
        if (!m_reasoningEffort.isEmpty()) {
            return QStringLiteral("%1 (%2)").arg(label, formatGrokEffortLabel(m_reasoningEffort));
        }
        return label;
    }
    const QString fromArgs = AbstractCli::getModel();
    if (!fromArgs.isEmpty()) {
        return fromArgs;
    }
    return QStringLiteral("grok-4.7");
}

bool CliGrok::canGenSvg() const { return true; }
bool CliGrok::canGenImages() const { return true; }
bool CliGrok::canGenVideosFromText() const { return false; }
bool CliGrok::canGenVideoFromImages() const { return true; }
bool CliGrok::canWebSearch() const { return true; }

QString CliGrok::getExecutable() const
{
    return QStringLiteral("grok");
}

QStringList CliGrok::promptArgs() const
{
    // `-p` placed last with no value makes `grok` run headlessly and read the
    // prompt from stdin (passing `-p -` would send the literal prompt "-").
    // `--always-approve` avoids interactive tool approval stalls; `--no-memory`
    // keeps automated calls stateless and avoids cross-session bleed.
    QStringList args{
        QStringLiteral("--always-approve"),
        QStringLiteral("--no-memory"),
    };
    if (!m_modelSlug.isEmpty()) {
        args << QStringLiteral("--model") << m_modelSlug;
    }
    if (!m_reasoningEffort.isEmpty()) {
        args << QStringLiteral("--reasoning-effort") << m_reasoningEffort;
    }
    args << QStringLiteral("-p");
    return args;
}

bool CliGrok::promptViaStdin() const
{
    return true;
}

QString CliGrok::preparePrompt(const QString &prompt) const
{
    if (prompt.contains(QString::fromLatin1(RASTER_IMAGE_PROMPT_MARKER))) {
        return QStringLiteral(
            "IMPORTANT: Use your image_gen / image_edit (GenerateImage) tool IMMEDIATELY to create the image described below. "
            "Do NOT list unrelated directories, run exploratory commands, or ask questions. "
            "Pass any referenced local input images via reference_image_paths. "
            "Ensure the resulting image file is saved at the exact requested filename in the current working directory "
            "(copy it there if your image tool wrote to another path), reply with the saved file path, then stop.\n\n")
            + prompt;
    }
    if (prompt.contains(QString::fromLatin1(WEB_SEARCH_PROMPT_MARKER))) {
        return QStringLiteral(
            "IMPORTANT: Use your web_search tool NOW to look up the information requested below. "
            "Do NOT explore local files or run shell commands. "
            "When finished, output ONLY the requested JSON object as plain text with no markdown fence.\n\n")
            + prompt;
    }
    return prompt;
}

CliErrorKind CliGrok::classifyError(const QString &errorOutput) const
{
    if (errorOutput.contains(QStringLiteral("not logged in"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("login required"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("grok login"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("authentication required"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("reauthenticate"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("invalid api key"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("401 unauthorized"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("session expired"), Qt::CaseInsensitive))
    {
        return CliErrorKind::AuthRequired;
    }

    if (errorOutput.contains(QStringLiteral("weekly limit"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("usage limit"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("plan limit"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("rate limit"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("rate limited"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("quota"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("limit reached"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("limit exceeded"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("too many requests"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("not available for this account"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("access required"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("RESOURCE_EXHAUSTED"))
        || errorOutput.contains(QStringLiteral("429")))
    {
        return CliErrorKind::QuotaExceeded;
    }

    return AbstractCli::classifyError(errorOutput);
}

DECLARE_CLI(CliGrok)

QList<CliGrok::ModelSpec> CliGrok::parseModelsOutput(const QString &stdoutText)
{
    QStringList slugs;
    static const QRegularExpression reBullet(
        QStringLiteral(R"(^\s*[-*]\s+([A-Za-z0-9._-]+)(?:\s+\(.*\))?\s*$)"));

    for (QString line : stdoutText.split(QLatin1Char('\n'))) {
        if (line.endsWith(QLatin1Char('\r'))) {
            line.chop(1);
        }
        const auto m = reBullet.match(line);
        if (!m.hasMatch()) {
            continue;
        }
        const QString slug = m.captured(1).trimmed();
        if (!slug.startsWith(QLatin1String("grok-"), Qt::CaseInsensitive)) {
            continue;
        }
        if (!slugs.contains(slug, Qt::CaseInsensitive)) {
            slugs.append(slug);
        }
    }

    QList<ModelSpec> out;
    out.reserve(slugs.size() * 2);
    for (const QString &slug : slugs) {
        const QString label = formatGrokSlugLabel(slug);
        out.append({slug, label, QStringLiteral("medium")});
        out.append({slug, label, QStringLiteral("high")});
    }
    return out;
}

void CliGrok::applyModelSpecs(const QList<ModelSpec> &specs)
{
    auto &pool = grokInstancePool();
    QList<AbstractCli *> children;
    children.reserve(specs.size());
    for (const ModelSpec &raw : specs) {
        ModelSpec s;
        s.slug = raw.slug.trimmed();
        s.displayName = raw.displayName.trimmed();
        s.reasoningEffort = raw.reasoningEffort.trimmed().toLower();
        if (s.slug.isEmpty()) {
            continue;
        }
        if (s.displayName.isEmpty()) {
            s.displayName = formatGrokSlugLabel(s.slug);
        }
        const QString key = grokPoolKey(s);
        CliGrok *cli = pool.value(key, nullptr);
        if (!cli) {
            cli = new CliGrok(s.slug, s.displayName, s.reasoningEffort);
            pool.insert(key, cli);
        }
        if (!children.contains(cli)) {
            children.append(cli);
        }
    }
    AbstractCli::replaceDynamicChildren(&instanceCliGrok, children);
}

void CliGrok::ensureInitialModelsLoaded()
{
    const QList<ModelSpec> cached = loadCachedGrokModels();
    applyModelSpecs(cached.isEmpty() ? fallbackGrokModels() : cached);
}

bool CliGrok::resolveModelByCliName(const QString &nameOrExecutable)
{
    static const QString prefix = QStringLiteral("Grok - ");
    if (!nameOrExecutable.startsWith(prefix, Qt::CaseInsensitive)) {
        return false;
    }

    static bool attemptedSyncDiscovery = false;
    if (!attemptedSyncDiscovery) {
        attemptedSyncDiscovery = true;
        discoverModelsSync();
    }
    for (AbstractCli *cli : AbstractCli::ALL_CLIS()) {
        if (cli && cli->getName().compare(nameOrExecutable, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }

    // Synthesize on-demand for arbitrary saved model names like "Grok - Grok 4.7 (XHigh)".
    QString rest = nameOrExecutable.mid(prefix.size()).trimmed();
    QString effort;
    static const QRegularExpression reEffort(
        QStringLiteral(R"(\s*\((none|minimal|low|medium|high|xhigh|max)\)\s*$)"),
        QRegularExpression::CaseInsensitiveOption);
    const auto m = reEffort.match(rest);
    if (m.hasMatch()) {
        effort = m.captured(1).toLower();
        rest = rest.left(m.capturedStart()).trimmed();
    }
    if (rest.isEmpty()) {
        return false;
    }
    QString slug = rest.toLower();
    slug.replace(QLatin1Char(' '), QLatin1Char('-'));
    ModelSpec spec{slug, rest, effort};
    const QString key = grokPoolKey(spec);
    auto &pool = grokInstancePool();
    CliGrok *cli = pool.value(key, nullptr);
    if (!cli) {
        cli = new CliGrok(spec.slug, spec.displayName, spec.reasoningEffort);
        pool.insert(key, cli);
    }
    QList<AbstractCli *> existing;
    for (AbstractCli *c : AbstractCli::ALL_CLIS()) {
        if (c && c != &instanceCliGrok
            && c->getExecutable() == QLatin1String("grok")) {
            existing.append(c);
        }
    }
    if (!existing.contains(cli)) {
        existing.append(cli);
        AbstractCli::replaceDynamicChildren(&instanceCliGrok, existing);
    }
    return true;
}

bool CliGrok::discoverModelsSync(int timeoutMs)
{
    if (!instanceCliGrok.isInstalled()) {
        return false;
    }

    QProcess process;
    instanceCliGrok.configureExecutableProcess(&process);
    process.setArguments({QStringLiteral("models")});
    process.setStandardInputFile(QProcess::nullDevice());
    process.start();

    if (!process.waitForStarted(timeoutMs)) {
        return false;
    }
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        return false;
    }

    const QList<ModelSpec> specs =
        parseModelsOutput(QString::fromUtf8(process.readAllStandardOutput()));
    if (specs.isEmpty()) {
        return false;
    }
    applyModelSpecs(specs);
    saveCachedGrokModels(specs);
    return true;
}

void CliGrok::refreshModelsAsync(QObject *context,
                                 std::function<void(bool liveSuccess)> callback)
{
    (void)AbstractCli::ALL_CLIS();

    if (!instanceCliGrok.isInstalled()) {
        if (callback) {
            callback(false);
        }
        return;
    }

    auto &state = asyncGrokRefreshState();
    if (callback) {
        state.listeners.append({QPointer<QObject>(context), std::move(callback)});
    }
    if (state.inFlight) {
        return;
    }
    state.inFlight = true;

    auto finish = [](bool liveSuccess) {
        auto &st = asyncGrokRefreshState();
        st.inFlight = false;
        const QList<PendingGrokRefreshListener> listeners = std::move(st.listeners);
        st.listeners.clear();
        for (const PendingGrokRefreshListener &listener : listeners) {
            if (listener.guard && listener.callback) {
                listener.callback(liveSuccess);
            }
        }
    };

    auto *process = new QProcess();
    instanceCliGrok.configureExecutableProcess(process);
    process->setStandardInputFile(QProcess::nullDevice());

    auto fired = std::make_shared<bool>(false);

    QObject::connect(process, &QProcess::finished,
                     process, [process, fired, finish](int exitCode, QProcess::ExitStatus exitStatus) {
        if (*fired) {
            return;
        }
        *fired = true;

        bool liveSuccess = false;
        if (process->error() != QProcess::FailedToStart
            && exitStatus == QProcess::NormalExit
            && exitCode == 0) {
            const QList<ModelSpec> specs =
                CliGrok::parseModelsOutput(QString::fromUtf8(process->readAllStandardOutput()));
            if (!specs.isEmpty()) {
                CliGrok::applyModelSpecs(specs);
                saveCachedGrokModels(specs);
                liveSuccess = true;
            }
        }
        finish(liveSuccess);
        process->deleteLater();
    });

    QObject::connect(process, &QProcess::errorOccurred,
                     process, [process, fired, finish](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || *fired) {
            return;
        }
        *fired = true;
        finish(false);
        process->deleteLater();
    });

    auto *timeout = new QTimer(process);
    timeout->setSingleShot(true);
    QObject::connect(timeout, &QTimer::timeout, process, [process]() { process->kill(); });
    timeout->start(15000);

    process->setArguments({QStringLiteral("models")});
    process->start();
}

void CliGrok::setModelsForTesting(const QList<ModelSpec> &specs)
{
    (void)AbstractCli::ALL_CLIS();
    applyModelSpecs(specs);
}

const bool CliGrok::s_hooksRegistered = []() {
    AbstractCli::registerDynamicInitializer(&CliGrok::ensureInitialModelsLoaded);
    AbstractCli::registerDynamicResolver(&CliGrok::resolveModelByCliName);
    return true;
}();
