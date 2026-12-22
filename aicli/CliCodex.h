#ifndef CLICODEX_H
#define CLICODEX_H

#include <QList>

#include "AbstractCli.h"

class CliCodex : public AbstractCli
{
public:
    struct ModelSpec {
        QString slug;
        QString displayName;
        QString reasoningEffort; // e.g. "medium", "high", "xhigh" (empty = config default)
    };

    explicit CliCodex(QString modelSlug = {},
                      QString displayName = {},
                      QString reasoningEffort = {});

    QString getName() const override;
    QString getDescription() const override;
    QString getModel() const override;
    bool canGenSvg() const override;
    bool canGenImages() const override;
    bool canGenVideosFromText() const override;
    bool canGenVideoFromImages() const override;
    QString getExecutable() const override;
    QStringList promptArgs() const override;
    CliErrorKind classifyError(const QString &errorOutput) const override;

    // Parse Codex's local `~/.codex/models_cache.json` into ordered model+effort
    // variants (only `visibility == "list"` entries, sorted by priority).
    static QList<ModelSpec> parseModelsCacheJson(const QByteArray &jsonBytes);

    // Re-read `~/.codex/models_cache.json` and update registered dynamic children
    // immediately (synchronous filesystem read; no subprocess).
    static bool refreshModelsFromCache();

    // Override registered dynamic model variants in memory (for deterministic tests).
    static void setModelsForTesting(const QList<ModelSpec> &specs);

private:
    static const bool s_hooksRegistered;
    static void ensureInitialModelsLoaded();
    static bool resolveModelByCliName(const QString &nameOrExecutable);
    static void applyModelSpecs(const QList<ModelSpec> &specs);

    QString m_modelSlug;
    QString m_displayName;
    QString m_reasoningEffort;
};

#endif // CLICODEX_H
