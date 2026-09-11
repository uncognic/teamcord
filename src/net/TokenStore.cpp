#include "net/TokenStore.h"

#include <QSettings>

#include <windows.h>
#include <dpapi.h>

namespace tc::tokens {

namespace {

const char *Key = "auth/token";

QByteArray transform(const QByteArray &input, bool encrypt)
{
    DATA_BLOB in { DWORD(input.size()), reinterpret_cast<BYTE *>(const_cast<char *>(input.constData())) };
    DATA_BLOB out {};
    const BOOL ok = encrypt
                        ? CryptProtectData(&in, L"teamcord", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)
                        : CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out);
    if (!ok)
        return {};
    QByteArray result(reinterpret_cast<const char *>(out.pbData), qsizetype(out.cbData));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return result;
}

} // namespace

QString load()
{
    const QByteArray stored = QByteArray::fromBase64(QSettings().value(QLatin1String(Key)).toByteArray());
    if (stored.isEmpty())
        return {};
    // fails if the blob came from another user or machine, which reads as logged out
    return QString::fromUtf8(transform(stored, false));
}

bool save(const QString &token)
{
    const QByteArray blob = transform(token.toUtf8(), true);
    if (blob.isEmpty())
        return false;
    QSettings().setValue(QLatin1String(Key), blob.toBase64());
    return true;
}

void clear()
{
    QSettings().remove(QLatin1String(Key));
}

} // namespace tc::tokens
