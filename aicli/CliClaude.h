#ifndef CLICLAUDE_H
#define CLICLAUDE_H

#include "AbstractCli.h"

class CliClaude : public AbstractCli
{
public:
    explicit CliClaude(QString modelSlug = {},
                       QString displayName = {},
                       QString effort = {});

    QString getName() const override;
    QString getDescription() const override;
    QString getModel() const override;
    bool canGenSvg() const override;
    bool canGenImages() const override;
    bool canGenVideosFromText() const override;
    bool canGenVideoFromImages() const override;
    QString getExecutable() const override;
    QStringList promptArgs() const override;
    QStringList translationPromptArgs() const override;
    QString extractTextFromOutput(const QByteArray &rawOutput) const override;
    QString parseMembership(const QString &versionOutput) const override;

private:
    static const bool s_hooksRegistered;
    static void ensureInitialModelsLoaded();
    static bool resolveModelByCliName(const QString &nameOrExecutable);

    QString m_modelSlug;
    QString m_displayName;
    QString m_effort;
};

#endif // CLICLAUDE_H
