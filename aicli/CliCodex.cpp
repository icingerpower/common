#include "CliCodex.h"

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace {

QString formatEffortLabel(const QString &effort)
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

QString codexHomeDir()
{
    const QString envHome = qEnvironmentVariable("CODEX_HOME").trimmed();
    if (!envHome.isEmpty()) {
        return envHome;
    }
    return QDir::homePath() + QStringLiteral("/.codex");
}

QString codexModelsCachePath()
{
    return codexHomeDir() + QStringLiteral("/models_cache.json");
}

QList<CliCodex::ModelSpec> fallbackCodexModels()
{
    return {
        {QStringLiteral("gpt-6.3-astra"), QStringLiteral("GPT-6.3-Astra"), QStringLiteral("medium")},
        {QStringLiteral("gpt-6.3-astra"), QStringLiteral("GPT-6.3-Astra"), QStringLiteral("high")},
        {QStringLiteral("gpt-6.3-astra"), QStringLiteral("GPT-6.3-Astra"), QStringLiteral("xhigh")},
        {QStringLiteral("gpt-6.2-sol"), QStringLiteral("GPT-6.2-Sol"), QStringLiteral("medium")},
        {QStringLiteral("gpt-6.2-sol"), QStringLiteral("GPT-6.2-Sol"), QStringLiteral("high")},
        {QStringLiteral("gpt-6.2-astra"), QStringLiteral("GPT-6.2-Astra"), QStringLiteral("medium")},
        {QStringLiteral("gpt-6.2-astra"), QStringLiteral("GPT-6.2-Astra"), QStringLiteral("high")},
        {QStringLiteral("gpt-6.1-terra"), QStringLiteral("GPT-6.1 Terra"), QStringLiteral("medium")},
        {QStringLiteral("gpt-6.1-terra"), QStringLiteral("GPT-6.1 Terra"), QStringLiteral("high")},
    };
}

// Never delete allocated CliCodex instances so any AbstractCli* handed to
// callers remains valid for the lifetime of the process even if the model cache
// later updates.
QHash<QString, CliCodex *> &codexInstancePool()
{
    static QHash<QString, CliCodex *> pool;
    return pool;
}

QString poolKeyFor(const CliCodex::ModelSpec &spec)
{
    return spec.slug.trimmed().toLower()
           + QLatin1Char('|')
           + spec.reasoningEffort.trimmed().toLower();
}

} // namespace

CliCodex::CliCodex(QString modelSlug, QString displayName, QString reasoningEffort)
    : m_modelSlug(std::move(modelSlug))
    , m_displayName(std::move(displayName))
    , m_reasoningEffort(std::move(reasoningEffort))
{
}

QString CliCodex::getName() const
{
    if (m_modelSlug.isEmpty()) {
        return QStringLiteral("Codex");
    }
    const QString label = m_displayName.isEmpty() ? m_modelSlug : m_displayName;
    if (!m_reasoningEffort.isEmpty()) {
        return QStringLiteral("Codex - %1 (%2)").arg(label, formatEffortLabel(m_reasoningEffort));
    }
    return QStringLiteral("Codex - ") + label;
}

QString CliCodex::getDescription() const
{
    if (m_modelSlug.isEmpty()) {
        return QStringLiteral("OpenAI Codex CLI (default model from ~/.codex/config.toml)");
    }
    const QString label = m_displayName.isEmpty() ? m_modelSlug : m_displayName;
    if (!m_reasoningEffort.isEmpty()) {
        return QStringLiteral("OpenAI Codex CLI (%1, effort: %2)")
            .arg(label, formatEffortLabel(m_reasoningEffort));
    }
    return QStringLiteral("OpenAI Codex CLI (%1)").arg(label);
}

QString CliCodex::getModel() const
{
    if (!m_modelSlug.isEmpty()) {
        const QString label = m_displayName.isEmpty() ? m_modelSlug : m_displayName;
        if (!m_reasoningEffort.isEmpty()) {
            return QStringLiteral("%1 (%2)").arg(label, formatEffortLabel(m_reasoningEffort));
        }
        return label;
    }
    const QString fromArgs = AbstractCli::getModel();
    if (!fromArgs.isEmpty()) {
        return fromArgs;
    }
    const QString configPath = codexHomeDir() + QStringLiteral("/config.toml");
    QFile f(configPath);
    if (f.open(QIODevice::ReadOnly)) {
        const QString content = QString::fromUtf8(f.readAll());
        static const QRegularExpression reModel(QStringLiteral(R"(^\s*model\s*=\s*["']([^"']+)["'])"),
                                                QRegularExpression::MultilineOption);
        const auto match = reModel.match(content);
        if (match.hasMatch()) {
            return match.captured(1);
        }
    }
    return QStringLiteral("Codex");
}

bool CliCodex::canGenSvg() const { return true; }
bool CliCodex::canGenImages() const { return true; }
bool CliCodex::canGenVideosFromText() const { return false; }
bool CliCodex::canGenVideoFromImages() const { return false; }

QString CliCodex::getExecutable() const
{
    return QStringLiteral("codex");
}

QStringList CliCodex::promptArgs() const
{
    // codex requires the `exec` subcommand for non-interactive use.
    // `-` tells it to read the prompt from stdin (same pipe as Claude's `-p -`).
    // --dangerously-bypass-approvals-and-sandbox grants full file-system access
    // so Codex can create image files and other outputs in the working directory.
    QStringList args{
        QStringLiteral("exec"),
        QStringLiteral("--dangerously-bypass-approvals-and-sandbox"),
    };
    if (!m_modelSlug.isEmpty()) {
        args << QStringLiteral("--model") << m_modelSlug;
    }
    if (!m_reasoningEffort.isEmpty()) {
        args << QStringLiteral("-c")
             << QStringLiteral("model_reasoning_effort=\"%1\"").arg(m_reasoningEffort);
    }
    args << QStringLiteral("-");
    return args;
}

CliErrorKind CliCodex::classifyError(const QString &errorOutput) const
{
    // Exact strings observed live (codex_login::auth::manager): "Failed to
    // refresh token: 401 Unauthorized: ... refresh_token_expired ... Please
    // log out and sign in again." — the CLI manages its own OAuth session
    // and needs a human to run `codex login` again.
    if (errorOutput.contains(QStringLiteral("refresh_token_expired"))
        || errorOutput.contains(QStringLiteral("Please try signing in again"))
        || errorOutput.contains(QStringLiteral("log out and sign in"), Qt::CaseInsensitive))
    {
        return CliErrorKind::AuthRequired;
    }
    if (errorOutput.contains(QStringLiteral("rate limit"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("usage limit"), Qt::CaseInsensitive)
        || errorOutput.contains(QStringLiteral("429")))
    {
        return CliErrorKind::QuotaExceeded;
    }
    return AbstractCli::classifyError(errorOutput);
}

DECLARE_CLI(CliCodex)

QList<CliCodex::ModelSpec> CliCodex::parseModelsCacheJson(const QByteArray &jsonBytes)
{
    const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes);
    if (!doc.isObject()) {
        return {};
    }
    const QJsonArray arr = doc.object().value(QStringLiteral("models")).toArray();
    struct RawEntry {
        QString slug;
        QString displayName;
        int priority = 9999;
        QString defaultEffort;
        QStringList supportedEfforts;
    };
    QList<RawEntry> visible;
    visible.reserve(arr.size());
    for (const QJsonValue &val : arr) {
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject obj = val.toObject();
        const QString vis = obj.value(QStringLiteral("visibility")).toString().trimmed();
        if (!vis.isEmpty() && vis.compare(QLatin1String("list"), Qt::CaseInsensitive) != 0) {
            continue;
        }
        const QString slug = obj.value(QStringLiteral("slug")).toString().trimmed();
        if (slug.isEmpty()) {
            continue;
        }
        RawEntry e;
        e.slug = slug;
        e.displayName = obj.value(QStringLiteral("display_name")).toString().trimmed();
        if (e.displayName.isEmpty()) {
            e.displayName = slug;
        }
        e.priority = obj.value(QStringLiteral("priority")).toInt(9999);
        e.defaultEffort = obj.value(QStringLiteral("default_reasoning_level")).toString().trimmed().toLower();
        for (const QJsonValue &lv : obj.value(QStringLiteral("supported_reasoning_levels")).toArray()) {
            if (lv.isObject()) {
                const QString eff = lv.toObject().value(QStringLiteral("effort")).toString().trimmed().toLower();
                if (!eff.isEmpty() && !e.supportedEfforts.contains(eff)) {
                    e.supportedEfforts.append(eff);
                }
            }
        }
        visible.append(std::move(e));
    }

    std::stable_sort(visible.begin(), visible.end(), [](const RawEntry &a, const RawEntry &b) {
        return a.priority < b.priority;
    });

    QList<ModelSpec> out;
    for (int idx = 0; idx < visible.size(); ++idx) {
        const RawEntry &e = visible.at(idx);
        // Expose Medium + High for every listed model, plus XHigh for the top
        // flagship models (priority rank 0..2 or "astra" models) so the selector
        // matches Antigravity's effort-tiered layout without overwhelming menus.
        const bool includeXHigh = (idx < 3) || e.slug.contains(QLatin1String("astra"), Qt::CaseInsensitive);
        QStringList desired = {QStringLiteral("medium"), QStringLiteral("high")};
        if (includeXHigh) {
            desired << QStringLiteral("xhigh");
        }
        QStringList picked;
        if (!e.supportedEfforts.isEmpty()) {
            for (const QString &d : desired) {
                if (e.supportedEfforts.contains(d)) {
                    picked << d;
                }
            }
            if (picked.isEmpty() && !e.defaultEffort.isEmpty()) {
                picked << e.defaultEffort;
            }
        } else {
            picked = desired;
        }
        if (picked.isEmpty()) {
            out.append(ModelSpec{e.slug, e.displayName, {}});
        } else {
            for (const QString &eff : picked) {
                out.append(ModelSpec{e.slug, e.displayName, eff});
            }
        }
    }
    return out;
}

void CliCodex::applyModelSpecs(const QList<ModelSpec> &specs)
{
    auto &pool = codexInstancePool();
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
            s.displayName = s.slug;
        }
        const QString key = poolKeyFor(s);
        CliCodex *cli = pool.value(key, nullptr);
        if (!cli) {
            cli = new CliCodex(s.slug, s.displayName, s.reasoningEffort);
            pool.insert(key, cli);
        }
        if (!children.contains(cli)) {
            children.append(cli);
        }
    }
    AbstractCli::replaceDynamicChildren(&instanceCliCodex, children);
}

bool CliCodex::refreshModelsFromCache()
{
    QFile f(codexModelsCachePath());
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QList<ModelSpec> specs = parseModelsCacheJson(f.readAll());
    if (specs.isEmpty()) {
        return false;
    }
    applyModelSpecs(specs);
    return true;
}

void CliCodex::ensureInitialModelsLoaded()
{
    if (!refreshModelsFromCache()) {
        applyModelSpecs(fallbackCodexModels());
    }
}

bool CliCodex::resolveModelByCliName(const QString &nameOrExecutable)
{
    static const QString prefix = QStringLiteral("Codex - ");
    if (!nameOrExecutable.startsWith(prefix, Qt::CaseInsensitive)) {
        return false;
    }
    // First refresh from cache in case Codex fetched newer models since startup.
    refreshModelsFromCache();
    for (AbstractCli *cli : AbstractCli::ALL_CLIS()) {
        if (cli && cli->getName().compare(nameOrExecutable, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    // Synthesize on-demand for arbitrary saved model names like
    // "Codex - GPT-6.3-Astra (Max)" or "Codex - gpt-6.3-astra".
    QString rest = nameOrExecutable.mid(prefix.size()).trimmed();
    QString effort;
    static const QRegularExpression reEffort(QStringLiteral(R"(\s*\((low|medium|high|xhigh|max|ultra|persistent)\)\s*$)"),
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
    const QString key = poolKeyFor(spec);
    auto &pool = codexInstancePool();
    CliCodex *cli = pool.value(key, nullptr);
    if (!cli) {
        cli = new CliCodex(spec.slug, spec.displayName, spec.reasoningEffort);
        pool.insert(key, cli);
    }
    // Append alongside existing Codex dynamic children.
    QList<AbstractCli *> existing;
    for (AbstractCli *c : AbstractCli::ALL_CLIS()) {
        if (c && c != &instanceCliCodex
            && c->getExecutable() == QLatin1String("codex")) {
            existing.append(c);
        }
    }
    if (!existing.contains(cli)) {
        existing.append(cli);
        AbstractCli::replaceDynamicChildren(&instanceCliCodex, existing);
    }
    return true;
}

void CliCodex::setModelsForTesting(const QList<ModelSpec> &specs)
{
    (void)AbstractCli::ALL_CLIS();
    applyModelSpecs(specs);
}

const bool CliCodex::s_hooksRegistered = []() {
    AbstractCli::registerDynamicInitializer(&CliCodex::ensureInitialModelsLoaded);
    AbstractCli::registerDynamicResolver(&CliCodex::resolveModelByCliName);
    return true;
}();
