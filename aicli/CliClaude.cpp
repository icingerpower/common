#include "CliClaude.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace {

QString formatClaudeEffortLabel(const QString &effort)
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

QHash<QString, CliClaude *> &claudeInstancePool()
{
    static QHash<QString, CliClaude *> pool;
    return pool;
}

} // namespace

CliClaude::CliClaude(QString modelSlug, QString displayName, QString effort)
    : m_modelSlug(std::move(modelSlug))
    , m_displayName(std::move(displayName))
    , m_effort(std::move(effort))
{
}

QString CliClaude::getName() const
{
    if (m_modelSlug.isEmpty()) {
        return QStringLiteral("Claude");
    }
    const QString label = m_displayName.isEmpty() ? m_modelSlug : m_displayName;
    if (!m_effort.isEmpty()) {
        return QStringLiteral("Claude - %1 (%2)").arg(label, formatClaudeEffortLabel(m_effort));
    }
    return QStringLiteral("Claude - ") + label;
}

QString CliClaude::getDescription() const
{
    if (m_modelSlug.isEmpty()) {
        return QStringLiteral("Anthropic Claude Code CLI");
    }
    const QString label = m_displayName.isEmpty() ? m_modelSlug : m_displayName;
    if (!m_effort.isEmpty()) {
        return QStringLiteral("Anthropic Claude Code CLI (%1, effort: %2)")
            .arg(label, formatClaudeEffortLabel(m_effort));
    }
    return QStringLiteral("Anthropic Claude Code CLI (%1)").arg(label);
}

QString CliClaude::getModel() const
{
    if (!m_modelSlug.isEmpty()) {
        const QString label = m_displayName.isEmpty() ? m_modelSlug : m_displayName;
        if (!m_effort.isEmpty()) {
            return QStringLiteral("%1 (%2)").arg(label, formatClaudeEffortLabel(m_effort));
        }
        return label;
    }
    const QString fromArgs = AbstractCli::getModel();
    if (!fromArgs.isEmpty()) {
        return fromArgs;
    }
    const QString settingsPath = QDir::homePath() + QStringLiteral("/.claude/settings.json");
    QFile f(settingsPath);
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        if (doc.isObject()) {
            const QString model = doc.object().value(QStringLiteral("model")).toString();
            if (!model.isEmpty()) {
                return model;
            }
        }
    }
    return QStringLiteral("Claude");
}

bool CliClaude::canGenSvg() const { return true; }
bool CliClaude::canGenImages() const { return false; }
bool CliClaude::canGenVideosFromText() const { return false; }
bool CliClaude::canGenVideoFromImages() const { return false; }

QString CliClaude::getExecutable() const
{
    return QStringLiteral("claude");
}

QStringList CliClaude::promptArgs() const
{
    QStringList args{
        QStringLiteral("-p"),
        QStringLiteral("-"),                         // read prompt from stdin
        QStringLiteral("--dangerously-skip-permissions"),
    };
    if (!m_modelSlug.isEmpty()) {
        args << QStringLiteral("--model") << m_modelSlug;
    }
    if (!m_effort.isEmpty()) {
        args << QStringLiteral("--effort") << m_effort;
    }
    return args;
}

QStringList CliClaude::translationPromptArgs() const
{
    QStringList args{
        QStringLiteral("-p"),
        QStringLiteral("-"),
        QStringLiteral("--dangerously-skip-permissions"),
        QStringLiteral("--no-session-persistence"),
        QStringLiteral("--tools"), QStringLiteral(""),
        QStringLiteral("--output-format"), QStringLiteral("stream-json"),
        QStringLiteral("--verbose"),
    };
    if (!m_modelSlug.isEmpty()) {
        args << QStringLiteral("--model") << m_modelSlug;
    }
    if (!m_effort.isEmpty()) {
        args << QStringLiteral("--effort") << m_effort;
    }
    return args;
}

QString CliClaude::extractTextFromOutput(const QByteArray &rawOutput) const
{
    // Output is stream-json: one JSON object per line.
    // Collect text from two sources and use whichever is longer:
    //   {"type":"result","result":"..."}  — final compiled response (may be tail-truncated)
    //   {"type":"assistant","message":{"content":[{"type":"text","text":"..."}]}}  — full turn
    QString resultText;
    QString assistantText;

    for (const QByteArray &line : rawOutput.split('\n')) {
        const QByteArray trimmed = line.trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(trimmed);
        if (!doc.isObject()) {
            continue;
        }
        const QJsonObject obj = doc.object();
        const QString type = obj.value(QStringLiteral("type")).toString();

        if (type == QStringLiteral("result")) {
            resultText = obj.value(QStringLiteral("result")).toString().trimmed();
            break;
        }

        if (type == QStringLiteral("assistant")) {
            const QJsonArray content = obj.value(QStringLiteral("message"))
                                           .toObject()
                                           .value(QStringLiteral("content"))
                                           .toArray();
            for (const QJsonValue &block : std::as_const(content)) {
                const QJsonObject blk = block.toObject();
                if (blk.value(QStringLiteral("type")).toString() == QStringLiteral("text")) {
                    const QString t = blk.value(QStringLiteral("text")).toString().trimmed();
                    if (!t.isEmpty()) {
                        if (!assistantText.isEmpty()) {
                            assistantText += QLatin1Char('\n');
                        }
                        assistantText += t;
                    }
                }
            }
        }
    }

    return (assistantText.size() > resultText.size()) ? assistantText : resultText;
}

QString CliClaude::parseMembership(const QString &versionOutput) const
{
    // `claude --version` currently outputs the version string only (e.g.
    // "claude/1.x.x linux-x64"). Membership information is not included.
    // To retrieve account/plan details, run: claude config list
    // and parse the "subscription" or "plan" key. Left as a future enhancement.
    Q_UNUSED(versionOutput)
    return {};
}

DECLARE_CLI(CliClaude)

void CliClaude::ensureInitialModelsLoaded()
{
    struct Preset {
        const char *slug;
        const char *label;
        const char *effort;
    };
    static constexpr Preset kPresets[] = {
        {"opus",   "Opus",   "high"},
        {"opus",   "Opus",   "medium"},
        {"sonnet", "Sonnet", "high"},
        {"sonnet", "Sonnet", "medium"},
        {"haiku",  "Haiku",  "medium"},
    };
    auto &pool = claudeInstancePool();
    QList<AbstractCli *> children;
    for (const Preset &p : kPresets) {
        const QString slug = QString::fromLatin1(p.slug);
        const QString label = QString::fromLatin1(p.label);
        const QString effort = QString::fromLatin1(p.effort);
        const QString key = slug + QLatin1Char('|') + effort;
        CliClaude *cli = pool.value(key, nullptr);
        if (!cli) {
            cli = new CliClaude(slug, label, effort);
            pool.insert(key, cli);
        }
        children.append(cli);
    }
    AbstractCli::replaceDynamicChildren(&instanceCliClaude, children);
}

bool CliClaude::resolveModelByCliName(const QString &nameOrExecutable)
{
    static const QString prefix = QStringLiteral("Claude - ");
    if (!nameOrExecutable.startsWith(prefix, Qt::CaseInsensitive)) {
        return false;
    }
    QString rest = nameOrExecutable.mid(prefix.size()).trimmed();
    QString effort;
    static const QRegularExpression reEffort(QStringLiteral(R"(\s*\((low|medium|high|xhigh|max)\)\s*$)"),
                                             QRegularExpression::CaseInsensitiveOption);
    const auto m = reEffort.match(rest);
    if (m.hasMatch()) {
        effort = m.captured(1).toLower();
        rest = rest.left(m.capturedStart()).trimmed();
    }
    if (rest.isEmpty()) {
        return false;
    }
    const QString slug = rest.toLower();
    const QString key = slug + QLatin1Char('|') + effort;
    auto &pool = claudeInstancePool();
    CliClaude *cli = pool.value(key, nullptr);
    if (!cli) {
        cli = new CliClaude(slug, rest, effort);
        pool.insert(key, cli);
    }
    QList<AbstractCli *> existing;
    for (AbstractCli *c : AbstractCli::ALL_CLIS()) {
        if (c && c != &instanceCliClaude
            && c->getExecutable() == QLatin1String("claude")) {
            existing.append(c);
        }
    }
    if (!existing.contains(cli)) {
        existing.append(cli);
        AbstractCli::replaceDynamicChildren(&instanceCliClaude, existing);
    }
    return true;
}

const bool CliClaude::s_hooksRegistered = []() {
    AbstractCli::registerDynamicInitializer(&CliClaude::ensureInitialModelsLoaded);
    AbstractCli::registerDynamicResolver(&CliClaude::resolveModelByCliName);
    return true;
}();
