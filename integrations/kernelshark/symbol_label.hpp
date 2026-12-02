#pragma once

#include <QRegularExpression>
#include <QString>

namespace fg {

inline QString compactFunctionName(const QString &name)
{
    if (!name.contains(QLatin1Char('.')))
        return name;
    static const QRegularExpression suffix(QStringLiteral(
        R"((?:\.(?:isra|constprop|part|clone|lto|lto_priv)\.\d+|\.(?:cold|hot)(?:\.\d+)?|\.llvm\.[0-9a-fA-F]+)+\z)"));
    const auto match = suffix.match(name);
    return match.hasMatch() && match.capturedStart() > 0 ? name.left(match.capturedStart()) : name;
}

} // namespace fg
