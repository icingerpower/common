#ifndef CLIGROK_H
#define CLIGROK_H

#include <QList>

#include "AbstractCli.h"

class CliGrok : public AbstractCli
{
public:
    struct ModelSpec {
        QString slug;
        QString displayName;
        QString reasoningEffort; // e.g. "medium", "high" (empty = CLI default)
    };

    explicit CliGrok(QString modelSlug = {},
                     QString displayName = {},
                     QString reasoningEffort = {});

    QString getName() const override;
    QString getDescription() const override;
    QString getModel() const override;
    bool canGenSvg() const override;
    bool canGenImages() const override;
    bool canGenVideosFromText() const override;
    bool canGenVideoFromImages() const override;
    bool canWebSearch() const override;
    QString getExecutable() const override;
    QStringList promptArgs() const override;
    // true: `grok -p` (with no prompt argument after `-p`) reads the prompt
    // cleanly from stdin. Passing `-p -` would send the literal string "-".
    bool promptViaStdin() const override;
    QString preparePrompt(const QString &prompt) const override;
    CliErrorKind classifyError(const QString &errorOutput) const override;

    // Parse the stdout of `grok models` into ordered xAI Grok model specs
    // (filters to `grok-*` slugs so third-party models stay under their own CLIs).
    static QList<ModelSpec> parseModelsOutput(const QString &stdoutText);

    // Query `grok models` asynchronously (coalescing concurrent callers into a
    // single QProcess), update ALL_CLIS() + the on-disk cache when non-empty,
    // and notify `callback(liveSuccess)` if `context` is still alive.
    static void refreshModelsAsync(QObject *context,
                                   std::function<void(bool liveSuccess)> callback);

    // Synchronous `grok models` refresh used as a fallback when a headless call
    // requests a dynamic `"Grok - ..."` model not yet in the cache.
    static bool discoverModelsSync(int timeoutMs = 10000);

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

#endif // CLIGROK_H
