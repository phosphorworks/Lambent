// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "GlobalShortcutsPortal.h"

#include <QDBusError>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QDir>
#include <QHash>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QStringList>
#include <Qt>

#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <utility>

Q_LOGGING_CATEGORY(lcGlobalShortcutsPortal, "phosphorshell.globalshortcuts")

namespace PhosphorShellApp {

QDBusArgument& operator<<(QDBusArgument& argument, const PortalShortcut& shortcut)
{
    argument.beginStructure();
    argument << shortcut.id << shortcut.data;
    argument.endStructure();
    return argument;
}

const QDBusArgument& operator>>(const QDBusArgument& argument, PortalShortcut& shortcut)
{
    argument.beginStructure();
    argument >> shortcut.id >> shortcut.data;
    argument.endStructure();
    return argument;
}

namespace {

constexpr qsizetype kMaxSessionIdLen = 256;

bool isValidPortalObjectPath(const QString& path)
{
    if (path.size() < 2 || path.size() > kMaxSessionIdLen || !path.startsWith(QLatin1Char('/'))
        || path.endsWith(QLatin1Char('/'))) {
        return false;
    }
    if (path == QLatin1String(GlobalShortcutsPortal::kDesktopObjectPath)) {
        return false;
    }
    bool prevSlash = false;
    for (const QChar ch : path) {
        if (ch == QLatin1Char('/')) {
            if (prevSlash) {
                return false;
            }
            prevSlash = true;
            continue;
        }
        prevSlash = false;
        const ushort code = ch.unicode();
        const bool isAsciiAlnum =
            (code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z') || (code >= '0' && code <= '9') || code == '_';
        if (!isAsciiAlnum) {
            return false;
        }
    }
    return true;
}

bool demarshalOptionsMap(const QVariant& raw, QVariantMap* out)
{
    if (!out) {
        return false;
    }
    if (raw.metaType().id() == QMetaType::QVariantMap) {
        *out = raw.toMap();
        return true;
    }
    if (raw.canConvert<QDBusArgument>()) {
        const auto arg = raw.value<QDBusArgument>();
        if (arg.currentSignature() != QLatin1String("a{sv}")) {
            return false;
        }
        *out = qdbus_cast<QVariantMap>(arg);
        return true;
    }
    return false;
}

bool demarshalShortcutsList(const QVariant& raw, PortalShortcutList* out)
{
    if (!out) {
        return false;
    }
    out->clear();
    if (raw.metaType() == QMetaType::fromType<PortalShortcutList>()) {
        const auto list = raw.value<PortalShortcutList>();
        if (static_cast<std::size_t>(list.size()) > GlobalShortcutsPortal::kMaxShortcutsPerSession) {
            return false;
        }
        *out = list;
        return true;
    }
    if (!raw.canConvert<QDBusArgument>()) {
        return false;
    }
    const auto arg = raw.value<QDBusArgument>();
    if (arg.currentSignature() != QLatin1String("a(sa{sv})")) {
        return false;
    }
    arg.beginArray();
    while (!arg.atEnd()) {
        if (static_cast<std::size_t>(out->size()) >= GlobalShortcutsPortal::kMaxShortcutsPerSession) {
            arg.endArray();
            out->clear();
            return false;
        }
        if (arg.currentSignature() != QLatin1String("(sa{sv})")) {
            arg.endArray();
            out->clear();
            return false;
        }
        PortalShortcut entry;
        arg >> entry;
        out->append(std::move(entry));
    }
    arg.endArray();
    return true;
}

PortalShortcutList convertIpcShortcuts(const QJsonArray& array)
{
    PortalShortcutList out;
    const qsizetype count =
        std::min<qsizetype>(array.size(), static_cast<qsizetype>(GlobalShortcutsPortal::kMaxShortcutsPerSession));
    out.reserve(count);
    for (qsizetype i = 0; i < count; ++i) {
        if (!array.at(i).isObject()) {
            continue;
        }
        const QJsonObject obj = array.at(i).toObject();
        const QString id = obj.value(QLatin1String("id")).toString();
        if (id.isEmpty()) {
            continue;
        }
        const QString description = obj.value(QLatin1String("description")).toString();
        const QString triggerDescription = obj.contains(QLatin1String("triggerDescription"))
            ? obj.value(QLatin1String("triggerDescription")).toString()
            : obj.value(QLatin1String("trigger_description")).toString();
        QVariantMap data;
        data.insert(QStringLiteral("description"), description);
        data.insert(QStringLiteral("trigger_description"), triggerDescription);
        out.append(PortalShortcut{id, std::move(data)});
    }
    return out;
}

constexpr qsizetype kMaxTriggerLen = 128;
constexpr qsizetype kMaxKeyTokenLen = 63;

constexpr quint32 kModNone = 0u;
constexpr quint32 kModShift = 1u << 0;
constexpr quint32 kModCtrl = 1u << 1;
constexpr quint32 kModAlt = 1u << 2;
constexpr quint32 kModSuper = 1u << 3;

bool isAsciiTriggerChar(QChar ch) noexcept
{
    const ushort code = ch.unicode();
    return code >= 0x20u && code < 0x7Fu;
}

quint32 parseModifierToken(QStringView token, bool allowPrimary) noexcept
{
    if (token.compare(QLatin1String("shift"), Qt::CaseInsensitive) == 0) {
        return kModShift;
    }
    if (token.compare(QLatin1String("ctrl"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("control"), Qt::CaseInsensitive) == 0
        || (allowPrimary && token.compare(QLatin1String("primary"), Qt::CaseInsensitive) == 0)) {
        return kModCtrl;
    }
    if (token.compare(QLatin1String("alt"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("mod1"), Qt::CaseInsensitive) == 0) {
        return kModAlt;
    }
    if (token.compare(QLatin1String("super"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("meta"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("logo"), Qt::CaseInsensitive) == 0
        || token.compare(QLatin1String("mod4"), Qt::CaseInsensitive) == 0) {
        return kModSuper;
    }
    return kModNone;
}

bool isModifierOrLockKeysym(xkb_keysym_t sym) noexcept
{
    switch (sym) {
    case XKB_KEY_Shift_L:
    case XKB_KEY_Shift_R:
    case XKB_KEY_Control_L:
    case XKB_KEY_Control_R:
    case XKB_KEY_Caps_Lock:
    case XKB_KEY_Shift_Lock:
    case XKB_KEY_Meta_L:
    case XKB_KEY_Meta_R:
    case XKB_KEY_Alt_L:
    case XKB_KEY_Alt_R:
    case XKB_KEY_Super_L:
    case XKB_KEY_Super_R:
    case XKB_KEY_Hyper_L:
    case XKB_KEY_Hyper_R:
    case XKB_KEY_Num_Lock:
    case XKB_KEY_Scroll_Lock:
    case XKB_KEY_Mode_switch:
    case XKB_KEY_ISO_Level3_Shift:
    case XKB_KEY_ISO_Level3_Latch:
    case XKB_KEY_ISO_Level3_Lock:
    case XKB_KEY_ISO_Level5_Shift:
    case XKB_KEY_ISO_Level5_Latch:
    case XKB_KEY_ISO_Level5_Lock:
        return true;
    default:
        return false;
    }
}

bool isAllowedWithoutNonShiftModifier(xkb_keysym_t sym) noexcept
{
    if (sym >= XKB_KEY_F1 && sym <= XKB_KEY_F35) {
        return true;
    }
    if (sym >= 0x1008FF00u && sym <= 0x1008FFFFu) {
        return true;
    }
    return sym == XKB_KEY_Print || sym == XKB_KEY_Pause;
}

bool canonicalizeKeyToken(QStringView token, QString* outCanonical, QString* outDisplay,
                          bool* outAllowedWithoutNonShiftMod)
{
    if (token.isEmpty() || token.size() > kMaxKeyTokenLen) {
        return false;
    }
    if (parseModifierToken(token, true) != kModNone) {
        return false;
    }
    for (const QChar ch : token) {
        const ushort code = ch.unicode();
        const bool ok =
            (code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z') || (code >= '0' && code <= '9') || code == '_';
        if (!ok) {
            return false;
        }
    }
    // Reject leading zeroes on function keys such as "F01".
    if ((token.at(0) == QLatin1Char('F') || token.at(0) == QLatin1Char('f')) && token.size() >= 2
        && token.at(1) == QLatin1Char('0')) {
        return false;
    }

    const QByteArray latin1 = token.toLatin1();
    if (latin1.isEmpty() || latin1.size() > kMaxKeyTokenLen) {
        return false;
    }

    xkb_keysym_t sym = xkb_keysym_from_name(latin1.constData(), XKB_KEYSYM_NO_FLAGS);
    if (sym == XKB_KEY_NoSymbol) {
        sym = xkb_keysym_from_name(latin1.constData(), XKB_KEYSYM_CASE_INSENSITIVE);
    }
    if (sym == XKB_KEY_NoSymbol) {
        if (token.compare(QLatin1String("enter"), Qt::CaseInsensitive) == 0) {
            sym = XKB_KEY_Return;
        } else if (token.compare(QLatin1String("esc"), Qt::CaseInsensitive) == 0) {
            sym = XKB_KEY_Escape;
        } else if (token.compare(QLatin1String("space"), Qt::CaseInsensitive) == 0) {
            sym = XKB_KEY_space;
        } else if (token.compare(QLatin1String("tab"), Qt::CaseInsensitive) == 0) {
            sym = XKB_KEY_Tab;
        } else if (token.compare(QLatin1String("backspace"), Qt::CaseInsensitive) == 0) {
            sym = XKB_KEY_BackSpace;
        } else if (token.compare(QLatin1String("del"), Qt::CaseInsensitive) == 0) {
            sym = XKB_KEY_Delete;
        } else if (token.compare(QLatin1String("ins"), Qt::CaseInsensitive) == 0) {
            sym = XKB_KEY_Insert;
        } else if (token.compare(QLatin1String("pageup"), Qt::CaseInsensitive) == 0
                   || token.compare(QLatin1String("pgup"), Qt::CaseInsensitive) == 0) {
            sym = XKB_KEY_Page_Up;
        } else if (token.compare(QLatin1String("pagedown"), Qt::CaseInsensitive) == 0
                   || token.compare(QLatin1String("pgdn"), Qt::CaseInsensitive) == 0) {
            sym = XKB_KEY_Page_Down;
        } else {
            return false;
        }
    }
    if (sym == XKB_KEY_NoSymbol || sym == XKB_KEY_VoidSymbol || sym == 0) {
        return false;
    }

    const xkb_keysym_t lower = xkb_keysym_to_lower(sym);
    if (lower == 0 || isModifierOrLockKeysym(lower)) {
        return false;
    }

    char nameBuf[64]{};
    const int len = xkb_keysym_get_name(lower, nameBuf, sizeof(nameBuf));
    if (len <= 0 || static_cast<std::size_t>(len) >= sizeof(nameBuf)) {
        return false;
    }

    *outCanonical = QString::fromLatin1(nameBuf, len);
    if (lower >= XKB_KEY_a && lower <= XKB_KEY_z) {
        *outDisplay = QString(QChar(static_cast<ushort>('A' + (lower - XKB_KEY_a))));
    } else if (lower == XKB_KEY_space) {
        *outDisplay = QStringLiteral("Space");
    } else {
        *outDisplay = *outCanonical;
    }
    *outAllowedWithoutNonShiftMod = isAllowedWithoutNonShiftModifier(lower);
    return true;
}

void formatTriggerStrings(quint32 mods, const QString& canonicalKey, const QString& displayKey, QString* outCanonical,
                          QString* outDisplay)
{
    QStringList canonicalParts;
    QStringList displayParts;
    if ((mods & kModSuper) != 0u) {
        canonicalParts.append(QStringLiteral("LOGO"));
        displayParts.append(QStringLiteral("Super"));
    }
    if ((mods & kModCtrl) != 0u) {
        canonicalParts.append(QStringLiteral("CTRL"));
        displayParts.append(QStringLiteral("Ctrl"));
    }
    if ((mods & kModAlt) != 0u) {
        canonicalParts.append(QStringLiteral("ALT"));
        displayParts.append(QStringLiteral("Alt"));
    }
    if ((mods & kModShift) != 0u) {
        canonicalParts.append(QStringLiteral("SHIFT"));
        displayParts.append(QStringLiteral("Shift"));
    }
    canonicalParts.append(canonicalKey);
    displayParts.append(displayKey);
    *outCanonical = canonicalParts.join(QLatin1Char('+'));
    *outDisplay = displayParts.join(QLatin1Char('+'));
}

bool normalizeShortcutTrigger(const QString& raw, QString* outCanonical, QString* outDisplay, QString* outError)
{
    outCanonical->clear();
    outDisplay->clear();
    if (outError) {
        outError->clear();
    }

    if (raw.size() > kMaxTriggerLen) {
        if (outError) {
            *outError = QStringLiteral("Shortcut trigger is too long.");
        }
        return false;
    }
    for (const QChar ch : raw) {
        if (!isAsciiTriggerChar(ch)) {
            if (outError) {
                *outError = QStringLiteral("Shortcut trigger contains unsupported characters.");
            }
            return false;
        }
    }

    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) {
        return true;
    }

    quint32 mods = kModNone;
    QStringView keyToken;
    const QStringView view(trimmed);

    if (view.startsWith(QLatin1Char('<'))) {
        if (view.contains(QLatin1Char('+'))) {
            if (outError) {
                *outError = QStringLiteral("Invalid shortcut syntax.");
            }
            return false;
        }
        QStringView rest = view;
        while (!rest.isEmpty() && rest.startsWith(QLatin1Char('<'))) {
            const qsizetype close = rest.indexOf(QLatin1Char('>'));
            if (close <= 1) {
                if (outError) {
                    *outError = QStringLiteral("Invalid shortcut modifier syntax.");
                }
                return false;
            }
            const QStringView tok = rest.sliced(1, close - 1);
            if (tok.contains(QLatin1Char('<')) || tok.contains(QLatin1Char(' '))) {
                if (outError) {
                    *outError = QStringLiteral("Invalid shortcut modifier syntax.");
                }
                return false;
            }
            const quint32 bit = parseModifierToken(tok, true);
            if (bit == kModNone || (mods & bit) != 0u) {
                if (outError) {
                    *outError = QStringLiteral("Invalid or duplicate shortcut modifier.");
                }
                return false;
            }
            mods |= bit;
            rest = rest.sliced(close + 1);
        }
        if (rest.isEmpty() || rest.contains(QLatin1Char('<')) || rest.contains(QLatin1Char('>'))
            || rest.contains(QLatin1Char(' '))) {
            if (outError) {
                *outError = QStringLiteral("Shortcut must include a non-modifier key.");
            }
            return false;
        }
        keyToken = rest;
    } else {
        if (view.contains(QLatin1Char('<')) || view.contains(QLatin1Char('>'))) {
            if (outError) {
                *outError = QStringLiteral("Invalid shortcut syntax.");
            }
            return false;
        }
        qsizetype pos = 0;
        while (pos < view.size()) {
            const qsizetype plus = view.indexOf(QLatin1Char('+'), pos);
            if (plus >= 0) {
                const QStringView tok = view.sliced(pos, plus - pos).trimmed();
                if (tok.isEmpty()) {
                    if (outError) {
                        *outError = QStringLiteral("Invalid shortcut syntax.");
                    }
                    return false;
                }
                const quint32 bit = parseModifierToken(tok, false);
                if (bit == kModNone || (mods & bit) != 0u) {
                    if (outError) {
                        *outError = QStringLiteral("Invalid or duplicate shortcut modifier.");
                    }
                    return false;
                }
                mods |= bit;
                pos = plus + 1;
                if (pos == view.size()) {
                    if (outError) {
                        *outError = QStringLiteral("Shortcut must end with a key.");
                    }
                    return false;
                }
            } else {
                keyToken = view.sliced(pos).trimmed();
                if (keyToken.isEmpty() || keyToken.contains(QLatin1Char(' '))) {
                    if (outError) {
                        *outError = QStringLiteral("Shortcut must include a valid key.");
                    }
                    return false;
                }
                break;
            }
        }
    }

    QString canonicalKey;
    QString displayKey;
    bool allowedAlone = false;
    if (!canonicalizeKeyToken(keyToken, &canonicalKey, &displayKey, &allowedAlone)) {
        if (outError) {
            *outError = QStringLiteral("Unsupported key in shortcut.");
        }
        return false;
    }

    const bool hasNonShiftMod = (mods & (kModCtrl | kModAlt | kModSuper)) != 0u;
    if (!hasNonShiftMod && !allowedAlone) {
        if (outError) {
            *outError = QStringLiteral("Include Ctrl, Alt, or Super with this key.");
        }
        return false;
    }

    formatTriggerStrings(mods, canonicalKey, displayKey, outCanonical, outDisplay);
    return true;
}

bool isStandaloneQtModifier(int qtKey) noexcept
{
    switch (qtKey) {
    case 0:
    case Qt::Key_unknown:
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Meta:
    case Qt::Key_Alt:
    case Qt::Key_AltGr:
    case Qt::Key_Super_L:
    case Qt::Key_Super_R:
    case Qt::Key_Hyper_L:
    case Qt::Key_Hyper_R:
    case Qt::Key_CapsLock:
    case Qt::Key_NumLock:
    case Qt::Key_ScrollLock:
    case Qt::Key_Mode_switch:
        return true;
    default:
        return false;
    }
}

bool formatQtKeyTrigger(int qtKey, int qtModifiers, QString* outCanonical, QString* outDisplay, QString* outError)
{
    outCanonical->clear();
    outDisplay->clear();
    if (outError) {
        outError->clear();
    }

    if (isStandaloneQtModifier(qtKey)) {
        return false;
    }

    quint32 mods = kModNone;
    if ((qtModifiers & Qt::MetaModifier) != 0) {
        mods |= kModSuper;
    }
    if ((qtModifiers & Qt::ControlModifier) != 0) {
        mods |= kModCtrl;
    }
    if ((qtModifiers & Qt::AltModifier) != 0) {
        mods |= kModAlt;
    }
    if ((qtModifiers & Qt::ShiftModifier) != 0) {
        mods |= kModShift;
    }

    QString canonicalKey;
    QString displayKey;
    bool allowedAlone = false;

    if ((qtModifiers & Qt::KeypadModifier) != 0) {
        QString kpToken;
        if (qtKey >= Qt::Key_0 && qtKey <= Qt::Key_9) {
            kpToken = QStringLiteral("KP_%1").arg(qtKey - Qt::Key_0);
        } else {
            switch (qtKey) {
            case Qt::Key_Enter:
            case Qt::Key_Return:
                kpToken = QStringLiteral("KP_Enter");
                break;
            case Qt::Key_Plus:
                kpToken = QStringLiteral("KP_Add");
                break;
            case Qt::Key_Minus:
                kpToken = QStringLiteral("KP_Subtract");
                break;
            case Qt::Key_Asterisk:
                kpToken = QStringLiteral("KP_Multiply");
                break;
            case Qt::Key_Slash:
                kpToken = QStringLiteral("KP_Divide");
                break;
            case Qt::Key_Period:
            case Qt::Key_Comma:
                kpToken = QStringLiteral("KP_Decimal");
                break;
            case Qt::Key_Equal:
                kpToken = QStringLiteral("KP_Equal");
                break;
            case Qt::Key_Home:
                kpToken = QStringLiteral("KP_Home");
                break;
            case Qt::Key_End:
                kpToken = QStringLiteral("KP_End");
                break;
            case Qt::Key_PageUp:
                kpToken = QStringLiteral("KP_Prior");
                break;
            case Qt::Key_PageDown:
                kpToken = QStringLiteral("KP_Next");
                break;
            case Qt::Key_Left:
                kpToken = QStringLiteral("KP_Left");
                break;
            case Qt::Key_Right:
                kpToken = QStringLiteral("KP_Right");
                break;
            case Qt::Key_Up:
                kpToken = QStringLiteral("KP_Up");
                break;
            case Qt::Key_Down:
                kpToken = QStringLiteral("KP_Down");
                break;
            case Qt::Key_Insert:
                kpToken = QStringLiteral("KP_Insert");
                break;
            case Qt::Key_Delete:
                kpToken = QStringLiteral("KP_Delete");
                break;
            default:
                break;
            }
        }
        if (!kpToken.isEmpty()) {
            if (!canonicalizeKeyToken(kpToken, &canonicalKey, &displayKey, &allowedAlone)) {
                if (outError) {
                    *outError = QStringLiteral("Unsupported key for a global shortcut.");
                }
                return false;
            }
            const bool hasNonShiftMod = (mods & (kModCtrl | kModAlt | kModSuper)) != 0u;
            if (!hasNonShiftMod && !allowedAlone) {
                if (outError) {
                    *outError = QStringLiteral("Include Ctrl, Alt, or Super with this key.");
                }
                return false;
            }
            formatTriggerStrings(mods, canonicalKey, displayKey, outCanonical, outDisplay);
            return true;
        }
    }

    QString rawToken;
    if (qtKey >= Qt::Key_A && qtKey <= Qt::Key_Z) {
        rawToken = QString(QChar(static_cast<ushort>('a' + (qtKey - Qt::Key_A))));
    } else if (qtKey >= Qt::Key_0 && qtKey <= Qt::Key_9) {
        rawToken = QString(QChar(static_cast<ushort>('0' + (qtKey - Qt::Key_0))));
    } else if (qtKey >= Qt::Key_F1 && qtKey <= Qt::Key_F35) {
        rawToken = QStringLiteral("F%1").arg(qtKey - Qt::Key_F1 + 1);
    } else {
        switch (qtKey) {
        case Qt::Key_Space:
            rawToken = QStringLiteral("space");
            break;
        case Qt::Key_Tab:
        case Qt::Key_Backtab:
            rawToken = QStringLiteral("Tab");
            break;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            rawToken = QStringLiteral("Return");
            break;
        case Qt::Key_Escape:
            rawToken = QStringLiteral("Escape");
            break;
        case Qt::Key_Backspace:
            rawToken = QStringLiteral("BackSpace");
            break;
        case Qt::Key_Delete:
            rawToken = QStringLiteral("Delete");
            break;
        case Qt::Key_Insert:
            rawToken = QStringLiteral("Insert");
            break;
        case Qt::Key_Home:
            rawToken = QStringLiteral("Home");
            break;
        case Qt::Key_End:
            rawToken = QStringLiteral("End");
            break;
        case Qt::Key_PageUp:
            rawToken = QStringLiteral("Page_Up");
            break;
        case Qt::Key_PageDown:
            rawToken = QStringLiteral("Page_Down");
            break;
        case Qt::Key_Left:
            rawToken = QStringLiteral("Left");
            break;
        case Qt::Key_Right:
            rawToken = QStringLiteral("Right");
            break;
        case Qt::Key_Up:
            rawToken = QStringLiteral("Up");
            break;
        case Qt::Key_Down:
            rawToken = QStringLiteral("Down");
            break;
        case Qt::Key_Print:
            rawToken = QStringLiteral("Print");
            break;
        case Qt::Key_Pause:
            rawToken = QStringLiteral("Pause");
            break;
        case Qt::Key_Minus:
            rawToken = QStringLiteral("minus");
            break;
        case Qt::Key_Underscore:
            rawToken = QStringLiteral("underscore");
            break;
        case Qt::Key_Equal:
            rawToken = QStringLiteral("equal");
            break;
        case Qt::Key_Plus:
            rawToken = QStringLiteral("plus");
            break;
        case Qt::Key_BracketLeft:
            rawToken = QStringLiteral("bracketleft");
            break;
        case Qt::Key_BraceLeft:
            rawToken = QStringLiteral("braceleft");
            break;
        case Qt::Key_BracketRight:
            rawToken = QStringLiteral("bracketright");
            break;
        case Qt::Key_BraceRight:
            rawToken = QStringLiteral("braceright");
            break;
        case Qt::Key_Backslash:
            rawToken = QStringLiteral("backslash");
            break;
        case Qt::Key_Bar:
            rawToken = QStringLiteral("bar");
            break;
        case Qt::Key_Semicolon:
            rawToken = QStringLiteral("semicolon");
            break;
        case Qt::Key_Colon:
            rawToken = QStringLiteral("colon");
            break;
        case Qt::Key_Apostrophe:
            rawToken = QStringLiteral("apostrophe");
            break;
        case Qt::Key_QuoteDbl:
            rawToken = QStringLiteral("quotedbl");
            break;
        case Qt::Key_QuoteLeft:
            rawToken = QStringLiteral("grave");
            break;
        case Qt::Key_AsciiTilde:
            rawToken = QStringLiteral("asciitilde");
            break;
        case Qt::Key_Comma:
            rawToken = QStringLiteral("comma");
            break;
        case Qt::Key_Less:
            rawToken = QStringLiteral("less");
            break;
        case Qt::Key_Period:
            rawToken = QStringLiteral("period");
            break;
        case Qt::Key_Greater:
            rawToken = QStringLiteral("greater");
            break;
        case Qt::Key_Slash:
            rawToken = QStringLiteral("slash");
            break;
        case Qt::Key_Question:
            rawToken = QStringLiteral("question");
            break;
        case Qt::Key_Exclam:
            rawToken = QStringLiteral("exclam");
            break;
        case Qt::Key_At:
            rawToken = QStringLiteral("at");
            break;
        case Qt::Key_NumberSign:
            rawToken = QStringLiteral("numbersign");
            break;
        case Qt::Key_Dollar:
            rawToken = QStringLiteral("dollar");
            break;
        case Qt::Key_Percent:
            rawToken = QStringLiteral("percent");
            break;
        case Qt::Key_AsciiCircum:
            rawToken = QStringLiteral("asciicircum");
            break;
        case Qt::Key_Ampersand:
            rawToken = QStringLiteral("ampersand");
            break;
        case Qt::Key_Asterisk:
            rawToken = QStringLiteral("asterisk");
            break;
        case Qt::Key_ParenLeft:
            rawToken = QStringLiteral("parenleft");
            break;
        case Qt::Key_ParenRight:
            rawToken = QStringLiteral("parenright");
            break;
        case Qt::Key_MediaPlay:
        case Qt::Key_MediaTogglePlayPause:
            rawToken = QStringLiteral("XF86AudioPlay");
            break;
        case Qt::Key_MediaPause:
            rawToken = QStringLiteral("XF86AudioPause");
            break;
        case Qt::Key_MediaStop:
            rawToken = QStringLiteral("XF86AudioStop");
            break;
        case Qt::Key_MediaNext:
            rawToken = QStringLiteral("XF86AudioNext");
            break;
        case Qt::Key_MediaPrevious:
            rawToken = QStringLiteral("XF86AudioPrev");
            break;
        case Qt::Key_VolumeMute:
            rawToken = QStringLiteral("XF86AudioMute");
            break;
        case Qt::Key_VolumeDown:
            rawToken = QStringLiteral("XF86AudioLowerVolume");
            break;
        case Qt::Key_VolumeUp:
            rawToken = QStringLiteral("XF86AudioRaiseVolume");
            break;
        case Qt::Key_MicMute:
            rawToken = QStringLiteral("XF86AudioMicMute");
            break;
        default:
            break;
        }
    }

    if (rawToken.isEmpty() || !canonicalizeKeyToken(rawToken, &canonicalKey, &displayKey, &allowedAlone)) {
        if (outError) {
            *outError = QStringLiteral("Unsupported key for a global shortcut.");
        }
        return false;
    }

    const bool hasNonShiftMod = (mods & (kModCtrl | kModAlt | kModSuper)) != 0u;
    if (!hasNonShiftMod && !allowedAlone) {
        if (outError) {
            *outError = QStringLiteral("Include Ctrl, Alt, or Super with this key.");
        }
        return false;
    }

    formatTriggerStrings(mods, canonicalKey, displayKey, outCanonical, outDisplay);
    return true;
}

QString globalShortcutsInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.GlobalShortcuts\">"
        "  <method name=\"CreateSession\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <method name=\"BindShortcuts\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "    <arg type=\"a(sa{sv})\" name=\"shortcuts\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <method name=\"ListShortcuts\">"
        "    <arg type=\"o\" name=\"handle\" direction=\"in\"/>"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "    <arg type=\"u\" name=\"response\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
        "  </method>"
        "  <method name=\"ConfigureShortcuts\">"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"in\"/>"
        "    <arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
        "  </method>"
        "  <signal name=\"Activated\">"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"out\"/>"
        "    <arg type=\"s\" name=\"shortcut_id\" direction=\"out\"/>"
        "    <arg type=\"t\" name=\"timestamp\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"out\"/>"
        "  </signal>"
        "  <signal name=\"Deactivated\">"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"out\"/>"
        "    <arg type=\"s\" name=\"shortcut_id\" direction=\"out\"/>"
        "    <arg type=\"t\" name=\"timestamp\" direction=\"out\"/>"
        "    <arg type=\"a{sv}\" name=\"options\" direction=\"out\"/>"
        "  </signal>"
        "  <signal name=\"ShortcutsChanged\">"
        "    <arg type=\"o\" name=\"session_handle\" direction=\"out\"/>"
        "    <arg type=\"a(sa{sv})\" name=\"shortcuts\" direction=\"out\"/>"
        "  </signal>"
        "  <property name=\"version\" type=\"u\" access=\"read\"/>"
        "</interface>");
}

QString requestInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Request\">"
        "  <method name=\"Close\"/>"
        "</interface>");
}

QString sessionInterfaceXml()
{
    return QStringLiteral(
        "<interface name=\"org.freedesktop.impl.portal.Session\">"
        "  <method name=\"Close\"/>"
        "  <signal name=\"Closed\"/>"
        "  <property name=\"version\" type=\"u\" access=\"read\"/>"
        "</interface>");
}

} // namespace

class GlobalShortcutsPortal::DesktopVirtualObject final : public QDBusVirtualObject
{
public:
    explicit DesktopVirtualObject(GlobalShortcutsPortal* owner)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return globalShortcutsInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        return m_owner && m_owner->handleDesktopMessage(message);
    }

private:
    QPointer<GlobalShortcutsPortal> m_owner;
};

class GlobalShortcutsPortal::RequestVirtualObject final : public QDBusVirtualObject
{
public:
    RequestVirtualObject(GlobalShortcutsPortal* owner, QString handlePath)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
        , m_handlePath(std::move(handlePath))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return requestInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& /*connection*/) override
    {
        const QString iface = message.interface();
        if ((iface.isEmpty() || iface == QLatin1String(kRequestInterface))
            && message.member() == QLatin1String("Close")) {
            if (!m_owner) {
                return false;
            }
            const QString handlePath = m_handlePath;
            m_owner->handleRequestClose(handlePath, message);
            return true;
        }
        return false;
    }

private:
    QPointer<GlobalShortcutsPortal> m_owner;
    QString m_handlePath;
};

class GlobalShortcutsPortal::SessionVirtualObject final : public QDBusVirtualObject
{
public:
    SessionVirtualObject(GlobalShortcutsPortal* owner, QString sessionHandle)
        : QDBusVirtualObject(nullptr)
        , m_owner(owner)
        , m_sessionHandle(std::move(sessionHandle))
    {
    }

    QString introspect(const QString& /*path*/) const override
    {
        return sessionInterfaceXml();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override
    {
        if (!m_owner) {
            return false;
        }
        const QString iface = message.interface();
        const QString member = message.member();

        if ((iface.isEmpty() || iface == QLatin1String(kSessionInterface)) && member == QLatin1String("Close")) {
            const QString sessionHandle = m_sessionHandle;
            m_owner->handleSessionClose(sessionHandle, message);
            return true;
        }

        if (iface == QLatin1String(kPropertiesInterface)) {
            const QVariantList args = message.arguments();
            if (member == QLatin1String("Get")) {
                if (args.size() != 2 || args.at(0).metaType().id() != QMetaType::QString
                    || args.at(1).metaType().id() != QMetaType::QString) {
                    connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                             QStringLiteral("Invalid Properties.Get arguments")));
                    return true;
                }
                const QString targetIface = args.at(0).toString();
                const QString propName = args.at(1).toString();
                if (!targetIface.isEmpty() && targetIface != QLatin1String(kSessionInterface)) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                    return true;
                }
                if (propName != QLatin1String("version")) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                    return true;
                }
                QDBusMessage reply = message.createReply();
                reply << QVariant::fromValue(QDBusVariant(kSessionVersion));
                connection.send(reply);
                return true;
            }
            if (member == QLatin1String("GetAll")) {
                if (args.size() != 1 || args.at(0).metaType().id() != QMetaType::QString) {
                    connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                             QStringLiteral("Invalid Properties.GetAll arguments")));
                    return true;
                }
                const QString targetIface = args.at(0).toString();
                if (!targetIface.isEmpty() && targetIface != QLatin1String(kSessionInterface)) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                    return true;
                }
                QDBusMessage reply = message.createReply();
                reply << QVariantMap{{QStringLiteral("version"), kSessionVersion}};
                connection.send(reply);
                return true;
            }
            if (member == QLatin1String("Set")) {
                if (args.size() != 3 || args.at(0).metaType().id() != QMetaType::QString
                    || args.at(1).metaType().id() != QMetaType::QString) {
                    connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                             QStringLiteral("Invalid Properties.Set arguments")));
                    return true;
                }
                const QString targetIface = args.at(0).toString();
                const QString propName = args.at(1).toString();
                if (!targetIface.isEmpty() && targetIface != QLatin1String(kSessionInterface)) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
                    return true;
                }
                if (propName != QLatin1String("version")) {
                    connection.send(
                        message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                    return true;
                }
                connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                         QStringLiteral("Session properties are read-only")));
                return true;
            }
        }
        return false;
    }

private:
    QPointer<GlobalShortcutsPortal> m_owner;
    QString m_sessionHandle;
};

void GlobalShortcutsPortal::registerDBusTypes()
{
    static std::once_flag once;
    std::call_once(once, [] {
        qDBusRegisterMetaType<PortalShortcut>();
        qDBusRegisterMetaType<PortalShortcutList>();
    });
}

GlobalShortcutsPortal::GlobalShortcutsPortal(QObject* parent)
    : GlobalShortcutsPortal(QDBusConnection::sessionBus(), QString::fromLatin1(kDefaultServiceName), parent)
{
}

GlobalShortcutsPortal::GlobalShortcutsPortal(QDBusConnection connection, QString serviceName, QObject* parent)
    : QObject(parent)
    , m_connection(std::move(connection))
    , m_serviceName(std::move(serviceName))
{
    registerDBusTypes();

    m_serviceWatcher.setWatchMode(QDBusServiceWatcher::WatchForUnregistration);
    if (m_connection.isConnected()) {
        m_serviceWatcher.setConnection(m_connection);
    }
    QObject::connect(&m_serviceWatcher, &QDBusServiceWatcher::serviceUnregistered, this,
                     &GlobalShortcutsPortal::handlePeerDisconnected);

    m_client.setConnectTimeout(1000);

    m_reconnectTimer.setSingleShot(true);
    QObject::connect(&m_reconnectTimer, &QTimer::timeout, this, &GlobalShortcutsPortal::attemptConnect);

    m_stopCloseTimer.setSingleShot(true);
    QObject::connect(&m_stopCloseTimer, &QTimer::timeout, this, [this]() {
        if (m_started || m_connectionGeneration != m_stopCloseGeneration) {
            return;
        }
        m_pendingStopCloseReplies = 0;
        m_client.close();
    });

    m_configureSaveTimer.setSingleShot(true);
    QObject::connect(&m_configureSaveTimer, &QTimer::timeout, this, &GlobalShortcutsPortal::handleConfigureSaveTimeout);

    QObject::connect(&m_client, &PhosphorIpc::IpcClient::connected, this, &GlobalShortcutsPortal::handleIpcConnected);
    QObject::connect(&m_client, &PhosphorIpc::IpcClient::closed, this, &GlobalShortcutsPortal::handleIpcClosed);
    QObject::connect(&m_client, &PhosphorIpc::IpcClient::eventReceived, this, &GlobalShortcutsPortal::handleIpcEvent);

    updateIpcAvailability();
}

GlobalShortcutsPortal::~GlobalShortcutsPortal()
{
    m_started = false;
    ++m_connectionGeneration;
    m_reconnectTimer.stop();
    m_stopCloseTimer.stop();
    m_configureSaveTimer.stop();
    m_pendingStopCloseReplies = 0;
    m_client.disconnect(this);
    clearAll(true, false, true, false);
    m_ipcConnected = false;
    m_client.close();
    unregisterPortalInternal(false);
}

QString GlobalShortcutsPortal::desktopIntrospectionXml()
{
    return globalShortcutsInterfaceXml();
}

QVariantMap GlobalShortcutsPortal::desktopProperties()
{
    return QVariantMap{{QStringLiteral("version"), kGlobalShortcutsVersion}};
}

void GlobalShortcutsPortal::setSocketPathOverride(std::optional<QString> path)
{
    if (m_socketOverride == path) {
        return;
    }
    const bool wasStarted = m_started;
    if (wasStarted) {
        stop();
    }
    m_socketOverride = std::move(path);
    updateIpcAvailability();
    if (wasStarted) {
        start();
    }
}

QString GlobalShortcutsPortal::effectiveSocketPath() const
{
    const QString raw = m_socketOverride.has_value() ? *m_socketOverride : qEnvironmentVariable("PHOSPHOR_SOCKET");
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty() || !QDir::isAbsolutePath(trimmed)) {
        return {};
    }
    return trimmed;
}

void GlobalShortcutsPortal::setRequestTimeoutMs(int timeoutMs)
{
    m_requestTimeoutMs = std::clamp(timeoutMs, 10, 60000);
}

void GlobalShortcutsPortal::updateIpcAvailability()
{
    const bool next = !effectiveSocketPath().isEmpty();
    if (m_ipcAvailable == next) {
        return;
    }
    m_ipcAvailable = next;
    Q_EMIT ipcAvailableChanged();
}

void GlobalShortcutsPortal::start()
{
    m_started = true;
    m_reconnectTimer.stop();
    if (m_stopCloseTimer.isActive() || m_pendingStopCloseReplies > 0) {
        m_stopCloseTimer.stop();
        m_pendingStopCloseReplies = 0;
        ++m_connectionGeneration;
        m_client.close();
    }
    updateIpcAvailability();
    if (!m_ipcAvailable) {
        return;
    }
    m_reconnectDelayMs = kInitialReconnectDelayMs;
    attemptConnect();
}

void GlobalShortcutsPortal::stop()
{
    const QPointer<GlobalShortcutsPortal> guard(this);
    m_started = false;
    m_reconnectTimer.stop();
    m_stopCloseTimer.stop();
    m_pendingStopCloseReplies = 0;
    const quint64 closeGen = ++m_connectionGeneration;

    const bool hadIpcConnected = std::exchange(m_ipcConnected, false);
    const bool hadSessions = !m_sessions.empty();
    const bool hadConfigureOpen = m_configureOpen;
    const bool hadConfigureDrafts = !m_configureDrafts.empty();
    const bool hadConfigureError = !m_configureError.isEmpty();

    QStringList remoteHandles;
    if (m_client.state() == PhosphorIpc::IpcClient::State::Connected && !m_sessions.empty()) {
        remoteHandles.reserve(static_cast<qsizetype>(m_sessions.size()));
        for (const ActiveSession& session : m_sessions) {
            if (!session.sessionHandle.isEmpty()) {
                remoteHandles.append(session.sessionHandle);
            }
        }
    }

    clearAll(true, false, false, false);

    if (!remoteHandles.isEmpty() && m_client.state() == PhosphorIpc::IpcClient::State::Connected) {
        m_stopCloseGeneration = closeGen;
        int queued = 0;
        for (const QString& sessionHandle : remoteHandles) {
            const qint64 callId =
                m_client.call(QStringLiteral("shortcuts"), QStringLiteral("closeSession"), QJsonArray{sessionHandle},
                              [guard, closeGen, sessionHandle](const PhosphorIpc::IpcReply& reply) {
                                  if (reply.isError()) {
                                      qCDebug(lcGlobalShortcutsPortal) << "shortcuts.closeSession failed on stop for"
                                                                       << sessionHandle << ":" << reply.errorCode;
                                  }
                                  if (!guard || guard->m_started || guard->m_connectionGeneration != closeGen) {
                                      return;
                                  }
                                  if (guard->m_pendingStopCloseReplies > 0) {
                                      --guard->m_pendingStopCloseReplies;
                                  }
                                  if (guard->m_pendingStopCloseReplies == 0) {
                                      guard->m_stopCloseTimer.stop();
                                      guard->m_client.close();
                                  }
                              });
            if (callId != 0) {
                ++queued;
            }
        }
        m_pendingStopCloseReplies = queued;
        if (queued > 0) {
            m_stopCloseTimer.start(kStopFlushTimeoutMs);
        } else {
            m_client.close();
        }
    } else {
        m_client.close();
    }

    if (hadConfigureOpen && guard) {
        Q_EMIT configureStateChanged();
    }
    if (hadConfigureDrafts && guard) {
        Q_EMIT configureShortcutsChanged();
    }
    if (hadConfigureError && guard) {
        Q_EMIT configureErrorChanged();
    }
    if (hadSessions && guard) {
        Q_EMIT sessionCountChanged();
    }
    if (hadIpcConnected && guard) {
        Q_EMIT ipcConnectedChanged();
    }
}

void GlobalShortcutsPortal::attemptConnect()
{
    if (!m_started) {
        return;
    }
    const QString path = effectiveSocketPath();
    if (path.isEmpty()) {
        return;
    }
    if (m_client.state() != PhosphorIpc::IpcClient::State::Unconnected) {
        return;
    }
    if (!m_client.connectToServer(path)) {
        scheduleReconnect();
    }
}

void GlobalShortcutsPortal::scheduleReconnect()
{
    if (!m_started || !m_ipcAvailable || m_reconnectTimer.isActive()) {
        return;
    }
    m_reconnectTimer.start(m_reconnectDelayMs);
    m_reconnectDelayMs = std::min(m_reconnectDelayMs * 2, kMaxReconnectDelayMs);
}

void GlobalShortcutsPortal::subscribeShortcutsEvents()
{
    auto sub = [this](const QString& signalName) {
        m_client.subscribe(QStringLiteral("shortcuts"), signalName, [signalName](const PhosphorIpc::IpcReply& reply) {
            if (reply.isError()) {
                qCDebug(lcGlobalShortcutsPortal)
                    << "Subscribe failed for shortcuts." << signalName << ":" << reply.errorCode;
            }
        });
    };
    sub(QStringLiteral("activated"));
    sub(QStringLiteral("deactivated"));
    sub(QStringLiteral("shortcutsChanged"));
}

void GlobalShortcutsPortal::handleIpcConnected()
{
    if (!m_started || m_client.state() != PhosphorIpc::IpcClient::State::Connected) {
        return;
    }
    m_reconnectDelayMs = kInitialReconnectDelayMs;
    m_reconnectTimer.stop();
    if (m_ipcConnected) {
        return;
    }
    m_ipcConnected = true;
    subscribeShortcutsEvents();
    Q_EMIT ipcConnectedChanged();
}

void GlobalShortcutsPortal::handleIpcClosed(const QString& reason)
{
    // Ignore superseded queued closed() signals after a new connection has started.
    if (m_client.state() != PhosphorIpc::IpcClient::State::Unconnected) {
        return;
    }
    qCDebug(lcGlobalShortcutsPortal) << "Phosphor IPC closed:" << reason;
    const QPointer<GlobalShortcutsPortal> guard(this);
    m_stopCloseTimer.stop();
    m_pendingStopCloseReplies = 0;
    ++m_connectionGeneration;
    const bool hadIpcConnected = std::exchange(m_ipcConnected, false);
    const bool hadSessions = !m_sessions.empty();
    const bool hadConfigureOpen = m_configureOpen;
    const bool hadConfigureDrafts = !m_configureDrafts.empty();
    const bool hadConfigureError = !m_configureError.isEmpty();
    clearAll(true, false, false, false);
    if (hadConfigureOpen && guard) {
        Q_EMIT configureStateChanged();
    }
    if (hadConfigureDrafts && guard) {
        Q_EMIT configureShortcutsChanged();
    }
    if (hadConfigureError && guard) {
        Q_EMIT configureErrorChanged();
    }
    if (hadIpcConnected && guard) {
        Q_EMIT ipcConnectedChanged();
    }
    if (hadSessions && guard) {
        Q_EMIT sessionCountChanged();
    }
    if (guard && m_started && m_ipcAvailable) {
        scheduleReconnect();
    }
}

void GlobalShortcutsPortal::handleIpcEvent(qint64 /*subscriptionId*/, const QString& target, const QString& signalName,
                                           const QJsonArray& args)
{
    if (!m_ipcConnected || !m_connection.isConnected()) {
        return;
    }
    if (target != QLatin1String("shortcuts") || args.isEmpty() || !args.first().isObject()) {
        return;
    }
    const QJsonObject payload = args.first().toObject();
    const QString sessionId = payload.value(QLatin1String("sessionId")).toString();
    if (!hasActiveSession(sessionId)) {
        return;
    }

    if (signalName == QLatin1String("activated") || signalName == QLatin1String("deactivated")) {
        const QString shortcutId = payload.value(QLatin1String("shortcutId")).toString();
        if (shortcutId.isEmpty()) {
            return;
        }
        const qint64 rawTs = payload.value(QLatin1String("timestamp")).toInteger(0);
        const quint64 timestamp = rawTs > 0 ? static_cast<quint64>(rawTs) : 0u;
        QDBusMessage sig = QDBusMessage::createSignal(
            QString::fromLatin1(kDesktopObjectPath), QString::fromLatin1(kGlobalShortcutsInterface),
            signalName == QLatin1String("activated") ? QStringLiteral("Activated") : QStringLiteral("Deactivated"));
        sig << QVariant::fromValue(QDBusObjectPath(sessionId)) << shortcutId << timestamp << QVariantMap{};
        m_connection.send(sig);
        return;
    }

    if (signalName == QLatin1String("shortcutsChanged")) {
        const QJsonValue shortcutsVal = payload.value(QLatin1String("shortcuts"));
        if (!shortcutsVal.isArray()) {
            return;
        }
        const QJsonArray shortcutsArray = shortcutsVal.toArray();
        const PortalShortcutList shortcuts = convertIpcShortcuts(shortcutsArray);
        emitShortcutsChanged(sessionId, shortcuts);
        if (m_configureSaving && sessionId == m_configureCommitSession) {
            m_configureCommitIpcShortcuts = shortcuts;
        } else if (m_configureOpen && !m_configureSaving && sessionId == m_configureSessionHandle) {
            resyncConfigureDrafts(shortcutsArray);
        }
    }
}

void GlobalShortcutsPortal::setExternallyRegistered(bool registered)
{
    if (m_ownsDesktopRegistration || m_registered == registered) {
        return;
    }
    const QPointer<GlobalShortcutsPortal> guard(this);
    m_registered = registered;
    if (registered) {
        if (m_connection.isConnected()) {
            m_serviceWatcher.setConnection(m_connection);
        }
    } else {
        clearAll(true, true, false, true);
    }
    if (guard) {
        Q_EMIT registeredChanged();
    }
}

bool GlobalShortcutsPortal::registerPortal()
{
    if (m_registered) {
        return true;
    }
    if (!m_connection.isConnected()) {
        qCWarning(lcGlobalShortcutsPortal) << "D-Bus connection is not open. GlobalShortcuts portal stays inert.";
        return false;
    }
    m_serviceWatcher.setConnection(m_connection);
    if (!m_serviceName.isEmpty() && !m_connection.registerService(m_serviceName)) {
        qCWarning(lcGlobalShortcutsPortal)
            << "Could not register D-Bus service" << m_serviceName << m_connection.lastError().message();
        return false;
    }
    m_desktopObject = std::make_unique<DesktopVirtualObject>(this);
    if (!m_connection.registerVirtualObject(QString::fromLatin1(kDesktopObjectPath), m_desktopObject.get(),
                                            QDBusConnection::SingleNode)) {
        qCWarning(lcGlobalShortcutsPortal)
            << "Could not register D-Bus object" << kDesktopObjectPath << m_connection.lastError().message();
        m_desktopObject.reset();
        if (!m_serviceName.isEmpty()) {
            m_connection.unregisterService(m_serviceName);
        }
        return false;
    }
    m_ownsDesktopRegistration = true;
    m_registered = true;
    Q_EMIT registeredChanged();
    return true;
}

void GlobalShortcutsPortal::unregisterPortal()
{
    const QPointer<GlobalShortcutsPortal> guard(this);
    clearAll(true, true, false, true);
    if (guard) {
        unregisterPortalInternal(true);
    }
}

void GlobalShortcutsPortal::unregisterPortalInternal(bool emitSignals)
{
    if (!m_registered) {
        return;
    }
    if (m_ownsDesktopRegistration) {
        m_connection.unregisterObject(QString::fromLatin1(kDesktopObjectPath));
        m_desktopObject.reset();
        if (!m_serviceName.isEmpty()) {
            m_connection.unregisterService(m_serviceName);
        }
        m_ownsDesktopRegistration = false;
    }
    m_registered = false;
    if (emitSignals) {
        Q_EMIT registeredChanged();
    }
}

QVariantMap GlobalShortcutsPortal::status() const
{
    return QVariantMap{
        {QStringLiteral("version"), kGlobalShortcutsVersion},
        {QStringLiteral("registered"), m_registered},
        {QStringLiteral("ipcAvailable"), m_ipcAvailable},
        {QStringLiteral("ipcConnected"), m_ipcConnected},
        {QStringLiteral("sessionCount"), sessionCount()},
        {QStringLiteral("pendingRequestCount"), static_cast<int>(m_pendingRequests.size())},
        {QStringLiteral("configureOpen"), m_configureOpen},
        {QStringLiteral("configureSaving"), m_configureSaving},
        {QStringLiteral("configureSessionHandle"), m_configureSessionHandle},
        {QStringLiteral("configureAppId"), m_configureAppId},
        {QStringLiteral("configureError"), m_configureError},
    };
}

bool GlobalShortcutsPortal::handleDesktopMessage(const QDBusMessage& message)
{
    const QString iface = message.interface();
    if (iface == QLatin1String(kPropertiesInterface)) {
        return handlePropertiesCall(message);
    }
    if (iface != QLatin1String(kGlobalShortcutsInterface) && !iface.isEmpty()) {
        return false;
    }

    const QString member = message.member();
    if (member == QLatin1String("CreateSession")) {
        return handleCreateSessionCall(message);
    }
    if (member == QLatin1String("BindShortcuts")) {
        return handleBindShortcutsCall(message);
    }
    if (member == QLatin1String("ListShortcuts")) {
        return handleListShortcutsCall(message);
    }
    if (member == QLatin1String("ConfigureShortcuts")) {
        return handleConfigureShortcutsCall(message);
    }
    return false;
}

bool GlobalShortcutsPortal::handlePropertiesCall(const QDBusMessage& message)
{
    const QString member = message.member();
    const QVariantList args = message.arguments();

    if (member == QLatin1String("Get")) {
        if (args.size() != 2 || args.at(0).metaType().id() != QMetaType::QString
            || args.at(1).metaType().id() != QMetaType::QString) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid Properties.Get arguments")));
            return true;
        }
        const QString targetIface = args.at(0).toString();
        const QString propName = args.at(1).toString();
        if (targetIface == QLatin1String(kGlobalShortcutsInterface)) {
            if (propName != QLatin1String("version")) {
                m_connection.send(message.createErrorReply(QDBusError::UnknownProperty,
                                                           QStringLiteral("Unknown GlobalShortcuts property")));
                return true;
            }
            QDBusMessage reply = message.createReply();
            reply << QVariant::fromValue(QDBusVariant(kGlobalShortcutsVersion));
            m_connection.send(reply);
            return true;
        }
        if (targetIface.isEmpty()) {
            if (propName == QLatin1String("version")) {
                QDBusMessage reply = message.createReply();
                reply << QVariant::fromValue(QDBusVariant(kGlobalShortcutsVersion));
                m_connection.send(reply);
                return true;
            }
            if (m_ownsDesktopRegistration) {
                m_connection.send(
                    message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                return true;
            }
            return false;
        }
        if (m_ownsDesktopRegistration) {
            m_connection.send(
                message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
            return true;
        }
        return false;
    }

    if (member == QLatin1String("GetAll")) {
        if (args.size() != 1 || args.at(0).metaType().id() != QMetaType::QString) {
            m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                       QStringLiteral("Invalid Properties.GetAll arguments")));
            return true;
        }
        const QString targetIface = args.at(0).toString();
        if (targetIface == QLatin1String(kGlobalShortcutsInterface)
            || (targetIface.isEmpty() && m_ownsDesktopRegistration)) {
            QDBusMessage reply = message.createReply();
            reply << desktopProperties();
            m_connection.send(reply);
            return true;
        }
        if (m_ownsDesktopRegistration) {
            m_connection.send(
                message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
            return true;
        }
        return false;
    }

    if (member == QLatin1String("Set")) {
        if (args.size() != 3 || args.at(0).metaType().id() != QMetaType::QString
            || args.at(1).metaType().id() != QMetaType::QString) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid Properties.Set arguments")));
            return true;
        }
        const QString targetIface = args.at(0).toString();
        const QString propName = args.at(1).toString();
        if (targetIface == QLatin1String(kGlobalShortcutsInterface)) {
            if (propName != QLatin1String("version")) {
                m_connection.send(message.createErrorReply(QDBusError::UnknownProperty,
                                                           QStringLiteral("Unknown GlobalShortcuts property")));
                return true;
            }
            m_connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                       QStringLiteral("GlobalShortcuts properties are read-only")));
            return true;
        }
        if (targetIface.isEmpty()) {
            if (propName == QLatin1String("version")) {
                m_connection.send(message.createErrorReply(QDBusError::PropertyReadOnly,
                                                           QStringLiteral("GlobalShortcuts properties are read-only")));
                return true;
            }
            if (m_ownsDesktopRegistration) {
                m_connection.send(
                    message.createErrorReply(QDBusError::UnknownProperty, QStringLiteral("Unknown property")));
                return true;
            }
            return false;
        }
        if (m_ownsDesktopRegistration) {
            m_connection.send(
                message.createErrorReply(QDBusError::UnknownInterface, QStringLiteral("Unknown interface")));
            return true;
        }
        return false;
    }

    return false;
}

bool GlobalShortcutsPortal::handleCreateSessionCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 4) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Expected 4 arguments for CreateSession")));
        return true;
    }
    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(2).metaType().id() != QMetaType::QString) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid argument types for CreateSession")));
        return true;
    }

    QVariantMap options;
    if (!demarshalOptionsMap(args.at(3), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    const QString sessionHandle = args.at(1).value<QDBusObjectPath>().path();
    const QString appId = args.at(2).toString();
    if (!isValidPortalObjectPath(handlePath) || !isValidPortalObjectPath(sessionHandle) || handlePath == sessionHandle
        || hasObjectPathInUse(handlePath) || hasObjectPathInUse(sessionHandle)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate session handle")));
        return true;
    }

    if (m_sessions.size() + pendingCreateSessionCount() >= kMaxActiveSessions) {
        m_connection.send(message.createErrorReply(QDBusError::LimitsExceeded,
                                                   QStringLiteral("Too many active global shortcuts sessions")));
        return true;
    }
    if (m_pendingRequests.size() >= kMaxPendingRequests) {
        m_connection.send(message.createErrorReply(QDBusError::LimitsExceeded,
                                                   QStringLiteral("Too many pending global shortcuts requests")));
        return true;
    }

    if (!m_started) {
        sendPortalReply(message, 2u);
        return true;
    }
    if (!m_ipcConnected && m_ipcAvailable && m_client.state() == PhosphorIpc::IpcClient::State::Unconnected) {
        attemptConnect();
    }
    if (m_client.state() == PhosphorIpc::IpcClient::State::Unconnected) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto reqObj = std::make_unique<RequestVirtualObject>(this, handlePath);
    if (!m_connection.registerVirtualObject(handlePath, reqObj.get(), QDBusConnection::SingleNode)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Could not register request handle")));
        return true;
    }
    reqObj->setParent(this);

    const quint64 reqId = ++m_nextRequestId;
    const quint64 gen = m_connectionGeneration;
    const QString ownerService = message.service();

    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, this, [this, reqId]() {
        handleRequestTimeout(reqId);
    });

    QDBusMessage delayed = message;
    delayed.setDelayedReply(true);

    m_pendingRequests.push_back(PendingRequest{
        .id = reqId,
        .connectionGeneration = gen,
        .kind = PendingKind::CreateSession,
        .handlePath = handlePath,
        .sessionHandle = sessionHandle,
        .appId = appId,
        .ownerService = ownerService,
        .message = delayed,
        .requestObject = reqObj.release(),
        .timeoutTimer = timer,
    });
    tellPendingRequests();
    watchPeer(ownerService);
    timer->start(m_requestTimeoutMs);

    const QPointer<GlobalShortcutsPortal> guard(this);
    const qint64 callId = m_client.call(
        QStringLiteral("shortcuts"), QStringLiteral("createSession"), QJsonArray{sessionHandle, appId},
        [guard, reqId, gen, sessionHandle](const PhosphorIpc::IpcReply& reply) {
            if (!guard) {
                return;
            }
            const bool ipcReady = guard->m_started && (guard->m_connectionGeneration == gen)
                && (guard->m_client.state() == PhosphorIpc::IpcClient::State::Connected);
            std::optional<PendingRequest> pending = guard->takePendingRequest(reqId);
            if (!pending.has_value()) {
                if (!reply.isError() && reply.result.toBool() && ipcReady && !guard->hasActiveSession(sessionHandle)) {
                    guard->closeRemoteSession(sessionHandle);
                }
                return;
            }
            guard->cleanupPendingRequest(*pending, false);
            if (!ipcReady || reply.isError() || !reply.result.toBool()) {
                guard->sendPortalReply(pending->message, 2u);
                guard->unwatchPeerIfUnused(pending->ownerService);
                return;
            }

            if (!guard->m_ipcConnected) {
                guard->handleIpcConnected();
                if (!guard) {
                    return;
                }
                if (!guard->m_started || guard->m_connectionGeneration != gen
                    || guard->m_client.state() != PhosphorIpc::IpcClient::State::Connected) {
                    guard->sendPortalReply(pending->message, 2u);
                    guard->unwatchPeerIfUnused(pending->ownerService);
                    return;
                }
            }

            auto sessionObj = std::make_unique<SessionVirtualObject>(guard.data(), sessionHandle);
            if (!guard->m_connection.registerVirtualObject(sessionHandle, sessionObj.get(),
                                                           QDBusConnection::SingleNode)) {
                guard->closeRemoteSession(sessionHandle);
                guard->sendPortalReply(pending->message, 2u);
                guard->unwatchPeerIfUnused(pending->ownerService);
                return;
            }
            sessionObj->setParent(guard.data());

            guard->m_sessions.push_back(ActiveSession{
                .sessionHandle = sessionHandle,
                .ownerService = pending->ownerService,
                .appId = pending->appId,
                .sessionObject = sessionObj.release(),
            });
            guard->sendPortalReply(pending->message, 0u);
            Q_EMIT guard->sessionCountChanged();
        });
    if (callId == 0) {
        if (std::optional<PendingRequest> pending = takePendingRequest(reqId)) {
            cleanupPendingRequest(*pending, false);
            sendPortalReply(pending->message, 2u);
            unwatchPeerIfUnused(pending->ownerService);
        }
    }
    return true;
}

bool GlobalShortcutsPortal::handleBindShortcutsCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 5) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Expected 5 arguments for BindShortcuts")));
        return true;
    }
    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(3).metaType().id() != QMetaType::QString) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid argument types for BindShortcuts")));
        return true;
    }

    PortalShortcutList shortcuts;
    if (!demarshalShortcutsList(args.at(2), &shortcuts)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid shortcuts list for BindShortcuts")));
        return true;
    }

    QVariantMap options;
    if (!demarshalOptionsMap(args.at(4), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    const QString sessionHandle = args.at(1).value<QDBusObjectPath>().path();
    if (!isValidPortalObjectPath(handlePath) || !isValidPortalObjectPath(sessionHandle) || handlePath == sessionHandle
        || hasObjectPathInUse(handlePath)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate request handle")));
        return true;
    }

    const auto sessionIt = std::find_if(m_sessions.begin(), m_sessions.end(), [&sessionHandle](const ActiveSession& s) {
        return s.sessionHandle == sessionHandle;
    });
    if (sessionIt == m_sessions.end()) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Unknown global shortcuts session handle")));
        return true;
    }
    if (message.service() != sessionIt->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this session")));
        return true;
    }

    QJsonArray ipcShortcuts;
    QSet<QString> seenIds;
    seenIds.reserve(shortcuts.size());
    for (const PortalShortcut& shortcut : shortcuts) {
        if (shortcut.id.trimmed().isEmpty() || seenIds.contains(shortcut.id)) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate shortcut id")));
            return true;
        }
        seenIds.insert(shortcut.id);

        QString description;
        if (shortcut.data.contains(QStringLiteral("description"))) {
            const QVariant rawDesc = shortcut.data.value(QStringLiteral("description"));
            if (rawDesc.metaType().id() != QMetaType::QString) {
                m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                           QStringLiteral("Shortcut description must be a string")));
                return true;
            }
            description = rawDesc.toString();
        }

        QString preferredTrigger;
        if (shortcut.data.contains(QStringLiteral("preferred_trigger"))) {
            const QVariant rawPref = shortcut.data.value(QStringLiteral("preferred_trigger"));
            if (rawPref.metaType().id() != QMetaType::QString) {
                m_connection.send(message.createErrorReply(
                    QDBusError::InvalidArgs, QStringLiteral("Shortcut preferred_trigger must be a string")));
                return true;
            }
            preferredTrigger = rawPref.toString();
        }

        QJsonObject entry;
        entry.insert(QLatin1String("id"), shortcut.id);
        entry.insert(QLatin1String("description"), description);
        if (!preferredTrigger.isEmpty()) {
            entry.insert(QLatin1String("preferredTrigger"), preferredTrigger);
        }
        ipcShortcuts.append(entry);
    }

    if (m_pendingRequests.size() >= kMaxPendingRequests) {
        m_connection.send(message.createErrorReply(QDBusError::LimitsExceeded,
                                                   QStringLiteral("Too many pending global shortcuts requests")));
        return true;
    }

    if (!m_ipcConnected) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto reqObj = std::make_unique<RequestVirtualObject>(this, handlePath);
    if (!m_connection.registerVirtualObject(handlePath, reqObj.get(), QDBusConnection::SingleNode)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Could not register request handle")));
        return true;
    }
    reqObj->setParent(this);

    const quint64 reqId = ++m_nextRequestId;
    const quint64 gen = m_connectionGeneration;
    const QString ownerService = message.service();

    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, this, [this, reqId]() {
        handleRequestTimeout(reqId);
    });

    QDBusMessage delayed = message;
    delayed.setDelayedReply(true);

    m_pendingRequests.push_back(PendingRequest{
        .id = reqId,
        .connectionGeneration = gen,
        .kind = PendingKind::BindShortcuts,
        .handlePath = handlePath,
        .sessionHandle = sessionHandle,
        .appId = sessionIt->appId,
        .ownerService = ownerService,
        .message = delayed,
        .requestObject = reqObj.release(),
        .timeoutTimer = timer,
    });
    tellPendingRequests();
    watchPeer(ownerService);
    timer->start(m_requestTimeoutMs);

    const QPointer<GlobalShortcutsPortal> guard(this);
    const qint64 callId =
        m_client.call(QStringLiteral("shortcuts"), QStringLiteral("bind"), QJsonArray{sessionHandle, ipcShortcuts},
                      [guard, reqId, gen, sessionHandle](const PhosphorIpc::IpcReply& reply) {
                          if (!guard) {
                              return;
                          }
                          std::optional<PendingRequest> pending = guard->takePendingRequest(reqId);
                          if (!pending.has_value()) {
                              return;
                          }
                          guard->cleanupPendingRequest(*pending, false);
                          if (guard->m_connectionGeneration != gen || !guard->m_ipcConnected || reply.isError()
                              || !reply.result.isArray() || !guard->hasActiveSession(sessionHandle)) {
                              guard->sendPortalReply(pending->message, 2u);
                              guard->unwatchPeerIfUnused(pending->ownerService);
                              return;
                          }

                          const QJsonArray boundArray = reply.result.toArray();
                          const PortalShortcutList bound = convertIpcShortcuts(boundArray);
                          QVariantMap results;
                          results.insert(QStringLiteral("shortcuts"), QVariant::fromValue(bound));
                          guard->sendPortalReply(pending->message, 0u, results);
                          guard->unwatchPeerIfUnused(pending->ownerService);
                          if (guard && guard->m_configureOpen && !guard->m_configureSaving
                              && guard->m_configureSessionHandle == sessionHandle) {
                              guard->resyncConfigureDrafts(boundArray);
                          }
                      });
    if (callId == 0) {
        if (std::optional<PendingRequest> pending = takePendingRequest(reqId)) {
            cleanupPendingRequest(*pending, false);
            sendPortalReply(pending->message, 2u);
            unwatchPeerIfUnused(pending->ownerService);
        }
    }
    return true;
}

bool GlobalShortcutsPortal::handleListShortcutsCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 2) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Expected 2 arguments for ListShortcuts")));
        return true;
    }
    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != qMetaTypeId<QDBusObjectPath>()) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid argument types for ListShortcuts")));
        return true;
    }

    const QString handlePath = args.at(0).value<QDBusObjectPath>().path();
    const QString sessionHandle = args.at(1).value<QDBusObjectPath>().path();
    if (!isValidPortalObjectPath(handlePath) || !isValidPortalObjectPath(sessionHandle) || handlePath == sessionHandle
        || hasObjectPathInUse(handlePath)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid or duplicate request handle")));
        return true;
    }

    const auto sessionIt = std::find_if(m_sessions.begin(), m_sessions.end(), [&sessionHandle](const ActiveSession& s) {
        return s.sessionHandle == sessionHandle;
    });
    if (sessionIt == m_sessions.end()) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Unknown global shortcuts session handle")));
        return true;
    }
    if (message.service() != sessionIt->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this session")));
        return true;
    }

    if (m_pendingRequests.size() >= kMaxPendingRequests) {
        m_connection.send(message.createErrorReply(QDBusError::LimitsExceeded,
                                                   QStringLiteral("Too many pending global shortcuts requests")));
        return true;
    }

    if (!m_ipcConnected) {
        sendPortalReply(message, 2u);
        return true;
    }

    auto reqObj = std::make_unique<RequestVirtualObject>(this, handlePath);
    if (!m_connection.registerVirtualObject(handlePath, reqObj.get(), QDBusConnection::SingleNode)) {
        m_connection.send(
            message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Could not register request handle")));
        return true;
    }
    reqObj->setParent(this);

    const quint64 reqId = ++m_nextRequestId;
    const quint64 gen = m_connectionGeneration;
    const QString ownerService = message.service();

    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, this, [this, reqId]() {
        handleRequestTimeout(reqId);
    });

    QDBusMessage delayed = message;
    delayed.setDelayedReply(true);

    m_pendingRequests.push_back(PendingRequest{
        .id = reqId,
        .connectionGeneration = gen,
        .kind = PendingKind::ListShortcuts,
        .handlePath = handlePath,
        .sessionHandle = sessionHandle,
        .appId = sessionIt->appId,
        .ownerService = ownerService,
        .message = delayed,
        .requestObject = reqObj.release(),
        .timeoutTimer = timer,
    });
    tellPendingRequests();
    watchPeer(ownerService);
    timer->start(m_requestTimeoutMs);

    const QPointer<GlobalShortcutsPortal> guard(this);
    const qint64 callId =
        m_client.call(QStringLiteral("shortcuts"), QStringLiteral("list"), QJsonArray{sessionHandle},
                      [guard, reqId, gen, sessionHandle](const PhosphorIpc::IpcReply& reply) {
                          if (!guard) {
                              return;
                          }
                          std::optional<PendingRequest> pending = guard->takePendingRequest(reqId);
                          if (!pending.has_value()) {
                              return;
                          }
                          guard->cleanupPendingRequest(*pending, false);
                          if (guard->m_connectionGeneration != gen || !guard->m_ipcConnected || reply.isError()
                              || !reply.result.isArray() || !guard->hasActiveSession(sessionHandle)) {
                              guard->sendPortalReply(pending->message, 2u);
                              guard->unwatchPeerIfUnused(pending->ownerService);
                              return;
                          }

                          const PortalShortcutList listed = convertIpcShortcuts(reply.result.toArray());
                          QVariantMap results;
                          results.insert(QStringLiteral("shortcuts"), QVariant::fromValue(listed));
                          guard->sendPortalReply(pending->message, 0u, results);
                          guard->unwatchPeerIfUnused(pending->ownerService);
                      });
    if (callId == 0) {
        if (std::optional<PendingRequest> pending = takePendingRequest(reqId)) {
            cleanupPendingRequest(*pending, false);
            sendPortalReply(pending->message, 2u);
            unwatchPeerIfUnused(pending->ownerService);
        }
    }
    return true;
}

bool GlobalShortcutsPortal::handleConfigureShortcutsCall(const QDBusMessage& message)
{
    const QVariantList args = message.arguments();
    if (args.size() != 3) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Expected 3 arguments for ConfigureShortcuts")));
        return true;
    }
    if (args.at(0).metaType().id() != qMetaTypeId<QDBusObjectPath>()
        || args.at(1).metaType().id() != QMetaType::QString) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid argument types for ConfigureShortcuts")));
        return true;
    }

    QVariantMap options;
    if (!demarshalOptionsMap(args.at(2), &options)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("Invalid options map")));
        return true;
    }

    if (options.contains(QStringLiteral("activation_token"))) {
        const QVariant rawToken = options.value(QStringLiteral("activation_token"));
        if (rawToken.metaType().id() != QMetaType::QString) {
            m_connection.send(
                message.createErrorReply(QDBusError::InvalidArgs, QStringLiteral("activation_token must be a string")));
            return true;
        }
    }

    const QString sessionHandle = args.at(0).value<QDBusObjectPath>().path();
    const QString parentWindow = args.at(1).toString();
    if (!isValidPortalObjectPath(sessionHandle)) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Invalid global shortcuts session handle")));
        return true;
    }

    const auto sessionIt = std::find_if(m_sessions.begin(), m_sessions.end(), [&sessionHandle](const ActiveSession& s) {
        return s.sessionHandle == sessionHandle;
    });
    if (sessionIt == m_sessions.end()) {
        m_connection.send(message.createErrorReply(QDBusError::InvalidArgs,
                                                   QStringLiteral("Unknown global shortcuts session handle")));
        return true;
    }
    if (message.service() != sessionIt->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this session")));
        return true;
    }

    if (!m_ipcConnected) {
        m_connection.send(
            message.createErrorReply(QDBusError::Failed, QStringLiteral("Compositor shortcut service is unavailable")));
        return true;
    }

    // Re-entrant ConfigureShortcuts while already open or loading.
    if (m_configureOpen) {
        if (m_configureSessionHandle == sessionHandle) {
            const QPointer<GlobalShortcutsPortal> guard(this);
            const bool parentChanged = (m_configureParentWindow != parentWindow);
            m_configureParentWindow = parentWindow;
            m_connection.send(message.createReply());
            if (parentChanged) {
                Q_EMIT configureStateChanged();
            }
            if (guard && guard->m_configureOpen && guard->m_configureSessionHandle == sessionHandle) {
                Q_EMIT configureFocusRequested();
            }
            return true;
        }
        m_connection.send(message.createErrorReply(
            QDBusError::Failed, QStringLiteral("Shortcut configuration is already open for another session")));
        return true;
    }
    if (m_pendingConfigureLoad.has_value()) {
        if (m_pendingConfigureLoad->sessionHandle == sessionHandle) {
            if (m_pendingConfigureLoad->extraMessages.size() + 1 >= kMaxPendingRequests) {
                m_connection.send(message.createErrorReply(
                    QDBusError::LimitsExceeded, QStringLiteral("Too many pending ConfigureShortcuts requests")));
                return true;
            }
            m_pendingConfigureLoad->parentWindow = parentWindow;
            QDBusMessage queued = message;
            queued.setDelayedReply(true);
            m_pendingConfigureLoad->extraMessages.push_back(std::move(queued));
            return true;
        }
        m_connection.send(message.createErrorReply(
            QDBusError::Failed, QStringLiteral("Shortcut configuration is already opening for another session")));
        return true;
    }

    const quint64 loadId = ++m_nextConfigureLoadId;
    const quint64 gen = m_connectionGeneration;
    const QString appId = sessionIt->appId;
    const QString ownerService = message.service();

    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    QObject::connect(timer, &QTimer::timeout, this, [this, loadId]() {
        handleConfigureLoadTimeout(loadId);
    });

    QDBusMessage delayed = message;
    delayed.setDelayedReply(true);

    m_pendingConfigureLoad = PendingConfigureLoad{
        .id = loadId,
        .connectionGeneration = gen,
        .sessionHandle = sessionHandle,
        .appId = appId,
        .ownerService = ownerService,
        .parentWindow = parentWindow,
        .message = delayed,
        .extraMessages = {},
        .timeoutTimer = timer,
    };
    watchPeer(ownerService);
    timer->start(m_requestTimeoutMs);

    const QPointer<GlobalShortcutsPortal> guard(this);
    const qint64 callId = m_client.call(
        QStringLiteral("shortcuts"), QStringLiteral("list"), QJsonArray{sessionHandle},
        [guard, loadId, gen, sessionHandle](const PhosphorIpc::IpcReply& reply) {
            if (!guard) {
                return;
            }
            if (!guard->m_pendingConfigureLoad.has_value() || guard->m_pendingConfigureLoad->id != loadId) {
                return;
            }
            PendingConfigureLoad pending = std::move(*guard->m_pendingConfigureLoad);
            guard->m_pendingConfigureLoad.reset();
            guard->cleanupConfigureLoad(pending, false);

            if (guard->m_connectionGeneration != gen || !guard->m_ipcConnected || reply.isError()
                || !reply.result.isArray() || !guard->hasActiveSession(sessionHandle)) {
                if (guard->m_connection.isConnected()) {
                    const QString errMsg = reply.isError() && !reply.errorMessage.isEmpty()
                        ? reply.errorMessage
                        : QStringLiteral("Could not load session shortcuts");
                    guard->m_connection.send(pending.message.createErrorReply(QDBusError::Failed, errMsg));
                    for (const QDBusMessage& extra : pending.extraMessages) {
                        guard->m_connection.send(extra.createErrorReply(QDBusError::Failed, errMsg));
                    }
                }
                guard->unwatchPeerIfUnused(pending.ownerService);
                return;
            }

            const bool hadError = !guard->m_configureError.isEmpty();
            ++guard->m_configureGeneration;
            guard->m_configureSaveTimer.stop();
            guard->m_configureOpen = true;
            guard->m_configureSaving = false;
            guard->m_configureCommitIpcShortcuts.reset();
            guard->m_configureCommitSession.clear();
            guard->m_configureSessionHandle = sessionHandle;
            guard->m_configureAppId = pending.appId;
            guard->m_configureParentWindow = pending.parentWindow;
            guard->m_configureError.clear();
            guard->populateConfigureDrafts(reply.result.toArray());

            if (guard->m_connection.isConnected()) {
                guard->m_connection.send(pending.message.createReply());
                for (const QDBusMessage& extra : pending.extraMessages) {
                    guard->m_connection.send(extra.createReply());
                }
            }
            guard->unwatchPeerIfUnused(pending.ownerService);

            if (guard) {
                Q_EMIT guard->configureShortcutsChanged();
            }
            if (hadError && guard) {
                Q_EMIT guard->configureErrorChanged();
            }
            if (guard) {
                Q_EMIT guard->configureStateChanged();
            }
        });
    if (callId == 0) {
        abortConfigureLoad(true, QDBusError::Failed, QStringLiteral("Could not query compositor shortcuts"), false);
    }
    return true;
}

void GlobalShortcutsPortal::handleConfigureLoadTimeout(quint64 loadId)
{
    if (!m_pendingConfigureLoad.has_value() || m_pendingConfigureLoad->id != loadId) {
        return;
    }
    abortConfigureLoad(true, QDBusError::TimedOut, QStringLiteral("Timed out loading session shortcuts"), false);
}

void GlobalShortcutsPortal::handleConfigureSaveTimeout()
{
    if (!m_configureOpen || !m_configureSaving || m_configureGeneration != m_configureSaveGeneration) {
        return;
    }
    const QPointer<GlobalShortcutsPortal> guard(this);
    ++m_configureGeneration;
    m_configureSaving = false;
    m_configureCommitIpcShortcuts.reset();
    m_configureCommitSession.clear();
    setConfigureErrorText(QStringLiteral("Timed out saving shortcuts to the compositor."));
    if (guard) {
        Q_EMIT configureStateChanged();
    }
}

QVariantList GlobalShortcutsPortal::configureShortcuts() const
{
    QVariantList out;
    out.reserve(static_cast<qsizetype>(m_configureDrafts.size()));
    for (const ConfigureDraftShortcut& draft : m_configureDrafts) {
        out.append(QVariantMap{
            {QStringLiteral("id"), draft.id},
            {QStringLiteral("description"), draft.description},
            {QStringLiteral("trigger"), draft.trigger},
            {QStringLiteral("triggerDescription"), draft.triggerDescription},
            {QStringLiteral("originalTrigger"), draft.originalTrigger},
            {QStringLiteral("modified"), draft.trigger != draft.originalTrigger},
            {QStringLiteral("conflict"), draft.conflict},
            {QStringLiteral("conflictWith"), draft.conflictWith},
        });
    }
    return out;
}

bool GlobalShortcutsPortal::configureHasConflicts() const noexcept
{
    return std::any_of(m_configureDrafts.begin(), m_configureDrafts.end(), [](const ConfigureDraftShortcut& draft) {
        return draft.conflict;
    });
}

bool GlobalShortcutsPortal::configureHasChanges() const noexcept
{
    return std::any_of(m_configureDrafts.begin(), m_configureDrafts.end(), [](const ConfigureDraftShortcut& draft) {
        return draft.trigger != draft.originalTrigger;
    });
}

bool GlobalShortcutsPortal::isModifierKey(int qtKey) const noexcept
{
    return isStandaloneQtModifier(qtKey);
}

bool GlobalShortcutsPortal::setConfigureShortcutTrigger(const QString& shortcutId, const QString& trigger)
{
    if (!m_configureOpen || m_configureSaving) {
        return false;
    }
    const auto it = std::find_if(m_configureDrafts.begin(), m_configureDrafts.end(),
                                 [&shortcutId](const ConfigureDraftShortcut& draft) {
                                     return draft.id == shortcutId;
                                 });
    if (it == m_configureDrafts.end()) {
        setConfigureErrorText(QStringLiteral("Unknown shortcut '%1'.").arg(shortcutId));
        return false;
    }

    QString canonical;
    QString display;
    QString error;
    if (!normalizeShortcutTrigger(trigger, &canonical, &display, &error)) {
        setConfigureErrorText(error);
        return false;
    }

    const QPointer<GlobalShortcutsPortal> guard(this);
    const bool valueChanged = (it->trigger != canonical || it->triggerDescription != display);
    it->trigger = canonical;
    it->triggerDescription = display;
    recomputeConfigureConflicts();
    if (configureHasConflicts()) {
        setConfigureErrorText(QStringLiteral("Two shortcuts in this session cannot share the same key combination."));
    } else {
        setConfigureErrorText({});
    }
    if (valueChanged && guard) {
        Q_EMIT configureShortcutsChanged();
    }
    return true;
}

bool GlobalShortcutsPortal::captureConfigureShortcutKey(const QString& shortcutId, int qtKey, int qtModifiers)
{
    if (!m_configureOpen || m_configureSaving) {
        return false;
    }
    if (isStandaloneQtModifier(qtKey)) {
        return false;
    }
    const auto it = std::find_if(m_configureDrafts.begin(), m_configureDrafts.end(),
                                 [&shortcutId](const ConfigureDraftShortcut& draft) {
                                     return draft.id == shortcutId;
                                 });
    if (it == m_configureDrafts.end()) {
        setConfigureErrorText(QStringLiteral("Unknown shortcut '%1'.").arg(shortcutId));
        return false;
    }

    QString canonical;
    QString display;
    QString error;
    if (!formatQtKeyTrigger(qtKey, qtModifiers, &canonical, &display, &error)) {
        if (!error.isEmpty()) {
            setConfigureErrorText(error);
        }
        return false;
    }

    const QPointer<GlobalShortcutsPortal> guard(this);
    const bool valueChanged = (it->trigger != canonical || it->triggerDescription != display);
    it->trigger = canonical;
    it->triggerDescription = display;
    recomputeConfigureConflicts();
    if (configureHasConflicts()) {
        setConfigureErrorText(QStringLiteral("Two shortcuts in this session cannot share the same key combination."));
    } else {
        setConfigureErrorText({});
    }
    if (valueChanged && guard) {
        Q_EMIT configureShortcutsChanged();
    }
    return true;
}

bool GlobalShortcutsPortal::resetConfigureShortcut(const QString& shortcutId)
{
    if (!m_configureOpen || m_configureSaving) {
        return false;
    }
    const auto it = std::find_if(m_configureDrafts.begin(), m_configureDrafts.end(),
                                 [&shortcutId](const ConfigureDraftShortcut& draft) {
                                     return draft.id == shortcutId;
                                 });
    if (it == m_configureDrafts.end()) {
        return false;
    }
    const QPointer<GlobalShortcutsPortal> guard(this);
    const bool valueChanged =
        (it->trigger != it->originalTrigger || it->triggerDescription != it->originalTriggerDescription);
    it->trigger = it->originalTrigger;
    it->triggerDescription = it->originalTriggerDescription;
    recomputeConfigureConflicts();
    if (configureHasConflicts()) {
        setConfigureErrorText(QStringLiteral("Two shortcuts in this session cannot share the same key combination."));
    } else {
        setConfigureErrorText({});
    }
    if (valueChanged && guard) {
        Q_EMIT configureShortcutsChanged();
    }
    return true;
}

bool GlobalShortcutsPortal::applyConfiguredShortcuts(const QVariantList& updatedShortcuts)
{
    if (!m_configureOpen || m_configureSaving) {
        return false;
    }
    std::vector<ConfigureDraftShortcut> candidate = m_configureDrafts;
    for (const QVariant& item : updatedShortcuts) {
        if (item.metaType().id() != QMetaType::QVariantMap) {
            setConfigureErrorText(QStringLiteral("Each shortcut update must be an object."));
            return false;
        }
        const QVariantMap map = item.toMap();
        const QVariant idVar = map.value(QStringLiteral("id"));
        if (idVar.metaType().id() != QMetaType::QString) {
            setConfigureErrorText(QStringLiteral("Each shortcut update must include a string 'id'."));
            return false;
        }
        const QString id = idVar.toString();
        const auto it = std::find_if(candidate.begin(), candidate.end(), [&id](const ConfigureDraftShortcut& draft) {
            return draft.id == id;
        });
        if (it == candidate.end()) {
            setConfigureErrorText(QStringLiteral("Unknown shortcut '%1'.").arg(id));
            return false;
        }

        QVariant triggerVar;
        if (map.contains(QStringLiteral("trigger"))) {
            triggerVar = map.value(QStringLiteral("trigger"));
        } else if (map.contains(QStringLiteral("preferredTrigger"))) {
            triggerVar = map.value(QStringLiteral("preferredTrigger"));
        } else if (map.contains(QStringLiteral("preferred_trigger"))) {
            triggerVar = map.value(QStringLiteral("preferred_trigger"));
        } else {
            setConfigureErrorText(QStringLiteral("Shortcut update for '%1' is missing a trigger.").arg(id));
            return false;
        }
        if (triggerVar.metaType().id() != QMetaType::QString) {
            setConfigureErrorText(QStringLiteral("Shortcut trigger for '%1' must be a string.").arg(id));
            return false;
        }

        QString canonical;
        QString display;
        QString error;
        if (!normalizeShortcutTrigger(triggerVar.toString(), &canonical, &display, &error)) {
            setConfigureErrorText(error);
            return false;
        }
        it->trigger = canonical;
        it->triggerDescription = display;
    }

    auto savedDrafts = std::move(m_configureDrafts);
    m_configureDrafts = std::move(candidate);
    recomputeConfigureConflicts();
    if (configureHasConflicts()) {
        m_configureDrafts = std::move(savedDrafts);
        recomputeConfigureConflicts();
        setConfigureErrorText(QStringLiteral("Two shortcuts in this session cannot share the same key combination."));
        return false;
    }

    const QPointer<GlobalShortcutsPortal> guard(this);
    setConfigureErrorText({});
    if (!guard) {
        return false;
    }
    Q_EMIT configureShortcutsChanged();
    if (!guard || !guard->m_configureOpen || guard->m_configureSaving) {
        return false;
    }
    return commitConfigure();
}

bool GlobalShortcutsPortal::commitConfigure()
{
    if (!m_configureOpen || m_configureSaving) {
        return false;
    }
    if (configureHasConflicts()) {
        setConfigureErrorText(QStringLiteral("Resolve duplicate shortcut triggers before saving."));
        return false;
    }
    if (!m_ipcConnected || !hasActiveSession(m_configureSessionHandle)) {
        setConfigureErrorText(QStringLiteral("Compositor shortcut service is unavailable."));
        return false;
    }

    QJsonArray ipcShortcuts;
    QJsonArray priorIpcShortcuts;
    QHash<QString, QString> requestedTriggers;
    requestedTriggers.reserve(static_cast<qsizetype>(m_configureDrafts.size()));
    for (const ConfigureDraftShortcut& draft : m_configureDrafts) {
        QJsonObject entry;
        entry.insert(QLatin1String("id"), draft.id);
        entry.insert(QLatin1String("description"), draft.description);
        if (!draft.trigger.isEmpty()) {
            entry.insert(QLatin1String("preferredTrigger"), draft.trigger);
            requestedTriggers.insert(draft.id,
                                     draft.triggerDescription.isEmpty() ? draft.trigger : draft.triggerDescription);
        }
        ipcShortcuts.append(entry);

        QJsonObject priorEntry;
        priorEntry.insert(QLatin1String("id"), draft.id);
        priorEntry.insert(QLatin1String("description"), draft.description);
        if (!draft.originalTrigger.isEmpty()) {
            priorEntry.insert(QLatin1String("preferredTrigger"), draft.originalTrigger);
        }
        priorIpcShortcuts.append(priorEntry);
    }

    const QString sessionHandle = m_configureSessionHandle;
    const quint64 gen = m_connectionGeneration;
    const quint64 cfgGen = ++m_configureGeneration;

    const QPointer<GlobalShortcutsPortal> guard(this);
    const qint64 callId = m_client.call(
        QStringLiteral("shortcuts"), QStringLiteral("bind"), QJsonArray{sessionHandle, ipcShortcuts},
        [guard, gen, cfgGen, sessionHandle, requestedTriggers, priorIpcShortcuts](const PhosphorIpc::IpcReply& reply) {
            if (!guard) {
                return;
            }
            if (guard->m_connectionGeneration != gen || guard->m_configureGeneration != cfgGen
                || !guard->m_configureOpen || guard->m_configureSessionHandle != sessionHandle) {
                return;
            }

            guard->m_configureSaveTimer.stop();
            const std::optional<PortalShortcutList> seenIpcShortcuts =
                std::exchange(guard->m_configureCommitIpcShortcuts, std::nullopt);
            guard->m_configureCommitSession.clear();

            if (!guard->m_ipcConnected || !guard->hasActiveSession(sessionHandle)) {
                guard->closeConfigureDialog(true);
                return;
            }
            if (reply.isError() || !reply.result.isArray()) {
                guard->m_configureSaving = false;
                const QString msg = reply.isError() && !reply.errorMessage.isEmpty()
                    ? reply.errorMessage
                    : QStringLiteral("Could not save shortcuts to the compositor.");
                guard->setConfigureErrorText(msg);
                if (guard) {
                    Q_EMIT guard->configureStateChanged();
                }
                return;
            }

            const QJsonArray boundArray = reply.result.toArray();
            QStringList rejectedTriggers;
            for (const QJsonValue& val : boundArray) {
                if (!val.isObject()) {
                    continue;
                }
                const QJsonObject obj = val.toObject();
                const QString id = obj.value(QLatin1String("id")).toString();
                if (!requestedTriggers.contains(id)) {
                    continue;
                }
                const bool bound = obj.contains(QLatin1String("bound"))
                    ? obj.value(QLatin1String("bound")).toBool()
                    : !obj.value(QLatin1String("triggerDescription")).toString().isEmpty();
                if (!bound) {
                    rejectedTriggers.append(requestedTriggers.value(id));
                }
            }

            if (!rejectedTriggers.isEmpty()) {
                // Roll back the session in Phosphor to the pre-dialog bindings so a
                // conflicting save never leaves previously bound shortcuts unbound,
                // while preserving each draft's pre-dialog originalTrigger for Reset.
                const QString conflictMsg =
                    QStringLiteral("Could not bind %1 because it conflicts with another shortcut.")
                        .arg(rejectedTriggers.join(QStringLiteral(", ")));
                const quint64 rollbackGen = ++guard->m_configureGeneration;
                const qint64 rollbackCallId = guard->m_client.call(
                    QStringLiteral("shortcuts"), QStringLiteral("bind"), QJsonArray{sessionHandle, priorIpcShortcuts},
                    [guard, gen, rollbackGen, sessionHandle, conflictMsg](const PhosphorIpc::IpcReply&) {
                        if (!guard || guard->m_connectionGeneration != gen
                            || guard->m_configureGeneration != rollbackGen || !guard->m_configureOpen
                            || guard->m_configureSessionHandle != sessionHandle) {
                            return;
                        }
                        guard->m_configureSaveTimer.stop();
                        guard->m_configureCommitIpcShortcuts.reset();
                        guard->m_configureCommitSession.clear();
                        guard->m_configureSaving = false;
                        guard->setConfigureErrorText(conflictMsg);
                        if (guard) {
                            Q_EMIT guard->configureStateChanged();
                        }
                    });
                if (rollbackCallId == 0) {
                    guard->m_configureSaving = false;
                    guard->setConfigureErrorText(conflictMsg);
                    if (guard) {
                        Q_EMIT guard->configureStateChanged();
                    }
                    return;
                }
                guard->m_configureCommitSession = sessionHandle;
                guard->m_configureCommitIpcShortcuts.reset();
                guard->m_configureSaveGeneration = rollbackGen;
                guard->m_configureSaveTimer.start(guard->m_requestTimeoutMs);
                return;
            }

            const PortalShortcutList boundPortal = convertIpcShortcuts(boundArray);
            const bool alreadyEmitted = seenIpcShortcuts.has_value() && (*seenIpcShortcuts == boundPortal);
            if (!alreadyEmitted) {
                guard->emitShortcutsChanged(sessionHandle, boundPortal);
            }

            guard->closeConfigureDialog(true);
        });

    if (callId == 0) {
        setConfigureErrorText(QStringLiteral("Could not send shortcut changes to the compositor."));
        return false;
    }

    m_configureSaving = true;
    m_configureCommitIpcShortcuts.reset();
    m_configureCommitSession = sessionHandle;
    m_configureSaveGeneration = cfgGen;
    m_configureSaveTimer.start(m_requestTimeoutMs);
    setConfigureErrorText({});
    if (guard) {
        Q_EMIT configureStateChanged();
    }
    return true;
}

void GlobalShortcutsPortal::cancelConfigure()
{
    if (m_pendingConfigureLoad.has_value()) {
        abortConfigureLoad(true, QDBusError::Failed, QStringLiteral("Shortcut configuration cancelled"), false);
    }
    if (!m_configureOpen) {
        return;
    }
    closeConfigureDialog(true);
}

void GlobalShortcutsPortal::handleRequestClose(const QString& handlePath, const QDBusMessage& message)
{
    const auto it =
        std::find_if(m_pendingRequests.begin(), m_pendingRequests.end(), [&handlePath](const PendingRequest& req) {
            return req.handlePath == handlePath;
        });
    if (it == m_pendingRequests.end()) {
        m_connection.send(message.createReply());
        return;
    }
    if (message.service() != it->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this request")));
        return;
    }

    m_connection.send(message.createReply());

    PendingRequest cancelled = std::move(*it);
    m_pendingRequests.erase(it);
    cleanupPendingRequest(cancelled, false);
    sendPortalReply(cancelled.message, 1u);
    unwatchPeerIfUnused(cancelled.ownerService);
}

void GlobalShortcutsPortal::handleRequestTimeout(quint64 requestId)
{
    std::optional<PendingRequest> pending = takePendingRequest(requestId);
    if (!pending.has_value()) {
        return;
    }
    cleanupPendingRequest(*pending, false);
    sendPortalReply(pending->message, 2u);
    unwatchPeerIfUnused(pending->ownerService);
}

void GlobalShortcutsPortal::handleSessionClose(const QString& sessionHandle, const QDBusMessage& message)
{
    const auto it = std::find_if(m_sessions.begin(), m_sessions.end(), [&sessionHandle](const ActiveSession& item) {
        return item.sessionHandle == sessionHandle;
    });
    if (it == m_sessions.end()) {
        m_connection.send(message.createReply());
        return;
    }
    if (message.service() != it->ownerService) {
        m_connection.send(
            message.createErrorReply(QDBusError::AccessDenied, QStringLiteral("Caller does not own this session")));
        return;
    }

    m_connection.send(message.createReply());

    const QPointer<GlobalShortcutsPortal> guard(this);
    ActiveSession removed = std::move(*it);
    m_sessions.erase(it);
    const QString ownerService = removed.ownerService;
    if (m_pendingConfigureLoad.has_value() && m_pendingConfigureLoad->sessionHandle == sessionHandle) {
        abortConfigureLoad(true, QDBusError::Failed, QStringLiteral("Session closed while opening configuration"),
                           false);
    }
    const bool closingConfiguredSession = m_configureOpen && m_configureSessionHandle == sessionHandle;
    const bool hadConfigureDrafts = closingConfiguredSession && !m_configureDrafts.empty();
    const bool hadConfigureError = closingConfiguredSession && !m_configureError.isEmpty();
    if (closingConfiguredSession) {
        closeConfigureDialog(false);
    }
    abortPendingForSession(sessionHandle);
    closeSessionEntry(removed, false, false);
    closeRemoteSession(sessionHandle);
    unwatchPeerIfUnused(ownerService);
    if (closingConfiguredSession && guard) {
        Q_EMIT configureStateChanged();
    }
    if (hadConfigureDrafts && guard) {
        Q_EMIT configureShortcutsChanged();
    }
    if (hadConfigureError && guard) {
        Q_EMIT configureErrorChanged();
    }
    if (guard) {
        Q_EMIT sessionCountChanged();
    }
}

void GlobalShortcutsPortal::handlePeerDisconnected(const QString& serviceName)
{
    if (serviceName.isEmpty()) {
        return;
    }

    const QPointer<GlobalShortcutsPortal> guard(this);
    if (m_pendingConfigureLoad.has_value() && m_pendingConfigureLoad->ownerService == serviceName) {
        abortConfigureLoad(false, QDBusError::Failed, QString(), false);
    }

    std::vector<PendingRequest> removedPending;
    for (auto it = m_pendingRequests.begin(); it != m_pendingRequests.end();) {
        if (it->ownerService == serviceName) {
            removedPending.push_back(std::move(*it));
            it = m_pendingRequests.erase(it);
        } else {
            ++it;
        }
    }

    std::vector<ActiveSession> removedSessions;
    bool closingConfiguredSession = false;
    for (auto it = m_sessions.begin(); it != m_sessions.end();) {
        if (it->ownerService == serviceName) {
            if (m_configureOpen && m_configureSessionHandle == it->sessionHandle) {
                closingConfiguredSession = true;
            }
            removedSessions.push_back(std::move(*it));
            it = m_sessions.erase(it);
        } else {
            ++it;
        }
    }

    const bool hadConfigureDrafts = closingConfiguredSession && !m_configureDrafts.empty();
    const bool hadConfigureError = closingConfiguredSession && !m_configureError.isEmpty();
    if (closingConfiguredSession) {
        closeConfigureDialog(false);
    }

    if (m_watchedPeers.remove(serviceName)) {
        m_serviceWatcher.removeWatchedService(serviceName);
    }

    for (PendingRequest& req : removedPending) {
        cleanupPendingRequest(req, false);
    }
    for (ActiveSession& session : removedSessions) {
        const QString sessionHandle = session.sessionHandle;
        closeSessionEntry(session, false, false);
        closeRemoteSession(sessionHandle);
    }

    if (closingConfiguredSession && guard) {
        Q_EMIT configureStateChanged();
    }
    if (hadConfigureDrafts && guard) {
        Q_EMIT configureShortcutsChanged();
    }
    if (hadConfigureError && guard) {
        Q_EMIT configureErrorChanged();
    }
    if (!removedSessions.empty() && guard) {
        Q_EMIT sessionCountChanged();
    }
}

bool GlobalShortcutsPortal::hasObjectPathInUse(const QString& path) const
{
    for (const PendingRequest& req : m_pendingRequests) {
        if (req.handlePath == path || (req.kind == PendingKind::CreateSession && req.sessionHandle == path)) {
            return true;
        }
    }
    for (const ActiveSession& session : m_sessions) {
        if (session.sessionHandle == path) {
            return true;
        }
    }
    return false;
}

bool GlobalShortcutsPortal::hasActiveSession(const QString& sessionHandle) const
{
    return std::any_of(m_sessions.begin(), m_sessions.end(), [&sessionHandle](const ActiveSession& session) {
        return session.sessionHandle == sessionHandle;
    });
}

std::size_t GlobalShortcutsPortal::pendingCreateSessionCount() const
{
    std::size_t count = 0;
    for (const PendingRequest& req : m_pendingRequests) {
        if (req.kind == PendingKind::CreateSession) {
            ++count;
        }
    }
    return count;
}

std::optional<GlobalShortcutsPortal::PendingRequest> GlobalShortcutsPortal::takePendingRequest(quint64 requestId)
{
    const auto it =
        std::find_if(m_pendingRequests.begin(), m_pendingRequests.end(), [requestId](const PendingRequest& req) {
            return req.id == requestId;
        });
    if (it == m_pendingRequests.end()) {
        return std::nullopt;
    }
    PendingRequest found = std::move(*it);
    m_pendingRequests.erase(it);
    return found;
}

void GlobalShortcutsPortal::watchPeer(const QString& serviceName)
{
    if (serviceName.isEmpty() || m_watchedPeers.contains(serviceName)) {
        return;
    }
    if (!m_connection.isConnected()) {
        return;
    }
    m_serviceWatcher.setConnection(m_connection);
    m_serviceWatcher.addWatchedService(serviceName);
    m_watchedPeers.insert(serviceName);

    // Close the TOCTOU window if the peer disconnected before the bus
    // registered our NameOwnerChanged match rule.
    QDBusMessage check =
        QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                                       QStringLiteral("org.freedesktop.DBus"), QStringLiteral("NameHasOwner"));
    check << serviceName;
    auto* watcher = new QDBusPendingCallWatcher(m_connection.asyncCall(check), this);
    const QPointer<GlobalShortcutsPortal> guard(this);
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, this,
                     [guard, serviceName](QDBusPendingCallWatcher* done) {
                         done->deleteLater();
                         if (!guard) {
                             return;
                         }
                         const QDBusPendingReply<bool> reply = *done;
                         if (!reply.isError() && !reply.value()) {
                             guard->handlePeerDisconnected(serviceName);
                         }
                     });
}

void GlobalShortcutsPortal::unwatchPeerIfUnused(const QString& serviceName)
{
    if (serviceName.isEmpty() || !m_watchedPeers.contains(serviceName)) {
        return;
    }
    if (m_pendingConfigureLoad.has_value() && m_pendingConfigureLoad->ownerService == serviceName) {
        return;
    }
    const bool stillPending =
        std::any_of(m_pendingRequests.begin(), m_pendingRequests.end(), [&serviceName](const PendingRequest& req) {
            return req.ownerService == serviceName;
        });
    if (stillPending) {
        return;
    }
    const bool stillHasSession =
        std::any_of(m_sessions.begin(), m_sessions.end(), [&serviceName](const ActiveSession& session) {
            return session.ownerService == serviceName;
        });
    if (stillHasSession) {
        return;
    }
    m_watchedPeers.remove(serviceName);
    m_serviceWatcher.removeWatchedService(serviceName);
}

void GlobalShortcutsPortal::sendPortalReply(const QDBusMessage& message, quint32 responseCode,
                                            const QVariantMap& results) const
{
    if (!m_connection.isConnected()) {
        return;
    }
    QDBusMessage reply = message.createReply();
    reply << responseCode << results;
    m_connection.send(reply);
}

void GlobalShortcutsPortal::emitShortcutsChanged(const QString& sessionHandle,
                                                 const PortalShortcutList& shortcuts) const
{
    if (!m_connection.isConnected() || sessionHandle.isEmpty()) {
        return;
    }
    QDBusMessage sig =
        QDBusMessage::createSignal(QString::fromLatin1(kDesktopObjectPath),
                                   QString::fromLatin1(kGlobalShortcutsInterface), QStringLiteral("ShortcutsChanged"));
    sig << QVariant::fromValue(QDBusObjectPath(sessionHandle)) << QVariant::fromValue(shortcuts);
    m_connection.send(sig);
}

void GlobalShortcutsPortal::cleanupPendingRequest(PendingRequest& request, bool synchronous)
{
    if (request.timeoutTimer) {
        QTimer* timer = request.timeoutTimer.data();
        request.timeoutTimer = nullptr;
        timer->stop();
        if (!synchronous) {
            timer->deleteLater();
        }
    }
    if (request.requestObject && !request.handlePath.isEmpty()) {
        m_connection.unregisterObject(request.handlePath);
        RequestVirtualObject* obj = request.requestObject.data();
        request.requestObject = nullptr;
        if (!synchronous) {
            obj->deleteLater();
        }
    }
    // The caller took the request out of the list.
    if (!synchronous) {
        tellPendingRequests();
    }
}

void GlobalShortcutsPortal::tellPendingRequests()
{
    if (m_toldPendingRequests != m_pendingRequests.size()) {
        m_toldPendingRequests = m_pendingRequests.size();
        Q_EMIT pendingRequestCountChanged();
    }
}

void GlobalShortcutsPortal::cleanupConfigureLoad(PendingConfigureLoad& load, bool synchronous)
{
    if (load.timeoutTimer) {
        QTimer* timer = load.timeoutTimer.data();
        load.timeoutTimer = nullptr;
        timer->stop();
        if (!synchronous) {
            timer->deleteLater();
        }
    }
}

void GlobalShortcutsPortal::abortConfigureLoad(bool sendError, QDBusError::ErrorType errorType,
                                               const QString& errorMessage, bool synchronous)
{
    if (!m_pendingConfigureLoad.has_value()) {
        return;
    }
    PendingConfigureLoad pending = std::move(*m_pendingConfigureLoad);
    m_pendingConfigureLoad.reset();
    cleanupConfigureLoad(pending, synchronous);
    if (sendError && m_connection.isConnected()) {
        m_connection.send(pending.message.createErrorReply(errorType, errorMessage));
        for (const QDBusMessage& extra : pending.extraMessages) {
            m_connection.send(extra.createErrorReply(errorType, errorMessage));
        }
    }
    if (!synchronous) {
        unwatchPeerIfUnused(pending.ownerService);
    }
}

void GlobalShortcutsPortal::closeConfigureDialog(bool emitQtSignals)
{
    const bool hadOpen = m_configureOpen;
    const bool hadSaving = m_configureSaving;
    const bool hadDrafts = !m_configureDrafts.empty();
    const bool hadError = !m_configureError.isEmpty();

    ++m_configureGeneration;
    m_configureSaveTimer.stop();
    m_configureOpen = false;
    m_configureSaving = false;
    m_configureCommitIpcShortcuts.reset();
    m_configureSessionHandle.clear();
    m_configureAppId.clear();
    m_configureParentWindow.clear();
    m_configureCommitSession.clear();
    m_configureError.clear();
    m_configureDrafts.clear();

    if (!emitQtSignals) {
        return;
    }
    const QPointer<GlobalShortcutsPortal> guard(this);
    if ((hadOpen || hadSaving) && guard) {
        Q_EMIT configureStateChanged();
    }
    if (hadDrafts && guard) {
        Q_EMIT configureShortcutsChanged();
    }
    if (hadError && guard) {
        Q_EMIT configureErrorChanged();
    }
}

void GlobalShortcutsPortal::setConfigureErrorText(const QString& error)
{
    if (m_configureError == error) {
        return;
    }
    m_configureError = error;
    Q_EMIT configureErrorChanged();
}

void GlobalShortcutsPortal::recomputeConfigureConflicts()
{
    for (ConfigureDraftShortcut& draft : m_configureDrafts) {
        draft.conflict = false;
        draft.conflictWith.clear();
    }
    for (std::size_t i = 0; i < m_configureDrafts.size(); ++i) {
        if (m_configureDrafts[i].trigger.isEmpty()) {
            continue;
        }
        for (std::size_t j = i + 1; j < m_configureDrafts.size(); ++j) {
            if (m_configureDrafts[j].trigger.compare(m_configureDrafts[i].trigger, Qt::CaseInsensitive) == 0) {
                const QString labelI = m_configureDrafts[i].description.isEmpty() ? m_configureDrafts[i].id
                                                                                  : m_configureDrafts[i].description;
                const QString labelJ = m_configureDrafts[j].description.isEmpty() ? m_configureDrafts[j].id
                                                                                  : m_configureDrafts[j].description;
                m_configureDrafts[i].conflict = true;
                if (m_configureDrafts[i].conflictWith.isEmpty()) {
                    m_configureDrafts[i].conflictWith = labelJ;
                }
                m_configureDrafts[j].conflict = true;
                if (m_configureDrafts[j].conflictWith.isEmpty()) {
                    m_configureDrafts[j].conflictWith = labelI;
                }
            }
        }
    }
}

void GlobalShortcutsPortal::populateConfigureDrafts(const QJsonArray& ipcShortcuts)
{
    m_configureDrafts.clear();
    const qsizetype count = std::min<qsizetype>(ipcShortcuts.size(), static_cast<qsizetype>(kMaxShortcutsPerSession));
    m_configureDrafts.reserve(static_cast<std::size_t>(count));
    for (qsizetype i = 0; i < count; ++i) {
        if (!ipcShortcuts.at(i).isObject()) {
            continue;
        }
        const QJsonObject obj = ipcShortcuts.at(i).toObject();
        const QString id = obj.value(QLatin1String("id")).toString();
        if (id.isEmpty()) {
            continue;
        }
        const QString description = obj.value(QLatin1String("description")).toString();
        const QString rawTriggerDesc = obj.contains(QLatin1String("triggerDescription"))
            ? obj.value(QLatin1String("triggerDescription")).toString()
            : obj.value(QLatin1String("trigger_description")).toString();
        const QString rawPreferred = obj.contains(QLatin1String("preferredTrigger"))
            ? obj.value(QLatin1String("preferredTrigger")).toString()
            : obj.value(QLatin1String("preferred_trigger")).toString();
        const bool isBound = obj.contains(QLatin1String("bound")) ? obj.value(QLatin1String("bound")).toBool()
                                                                  : !rawTriggerDesc.isEmpty();

        QString canonical;
        QString display;
        if (isBound) {
            if (!rawPreferred.isEmpty() && normalizeShortcutTrigger(rawPreferred, &canonical, &display, nullptr)) {
                if (!rawTriggerDesc.isEmpty()) {
                    display = rawTriggerDesc;
                }
            } else if (!rawTriggerDesc.isEmpty()
                       && normalizeShortcutTrigger(rawTriggerDesc, &canonical, &display, nullptr)) {
                display = rawTriggerDesc;
            } else {
                canonical = rawPreferred.isEmpty() ? rawTriggerDesc : rawPreferred;
                display = rawTriggerDesc.isEmpty() ? rawPreferred : rawTriggerDesc;
            }
        }

        m_configureDrafts.push_back(ConfigureDraftShortcut{
            .id = id,
            .description = description,
            .trigger = canonical,
            .triggerDescription = display,
            .originalTrigger = canonical,
            .originalTriggerDescription = display,
            .conflict = false,
            .conflictWith = {},
        });
    }
    recomputeConfigureConflicts();
}

void GlobalShortcutsPortal::resyncConfigureDrafts(const QJsonArray& ipcShortcuts)
{
    if (!m_configureOpen || m_configureSaving) {
        return;
    }
    const QPointer<GlobalShortcutsPortal> guard(this);
    const std::vector<ConfigureDraftShortcut> previous = std::move(m_configureDrafts);
    populateConfigureDrafts(ipcShortcuts);

    // Preserve unsaved user edits for matching shortcut IDs while adopting
    // updated authoritative originals and any added/removed shortcuts.
    for (ConfigureDraftShortcut& draft : m_configureDrafts) {
        const auto prevIt = std::find_if(previous.begin(), previous.end(), [&draft](const ConfigureDraftShortcut& old) {
            return old.id == draft.id;
        });
        if (prevIt != previous.end() && prevIt->trigger != prevIt->originalTrigger) {
            draft.trigger = prevIt->trigger;
            draft.triggerDescription = prevIt->triggerDescription;
        }
    }
    recomputeConfigureConflicts();
    if (configureHasConflicts()) {
        setConfigureErrorText(QStringLiteral("Two shortcuts in this session cannot share the same key combination."));
    } else if (!m_configureError.isEmpty()) {
        setConfigureErrorText({});
    }
    if (m_configureDrafts != previous && guard) {
        Q_EMIT configureShortcutsChanged();
    }
}

void GlobalShortcutsPortal::closeSessionEntry(ActiveSession& entry, bool emitClosedSignal, bool synchronous)
{
    if (emitClosedSignal && m_connection.isConnected() && !entry.sessionHandle.isEmpty()) {
        QDBusMessage closed = QDBusMessage::createSignal(entry.sessionHandle, QString::fromLatin1(kSessionInterface),
                                                         QStringLiteral("Closed"));
        m_connection.send(closed);
    }
    if (entry.sessionObject && !entry.sessionHandle.isEmpty()) {
        m_connection.unregisterObject(entry.sessionHandle);
        SessionVirtualObject* obj = entry.sessionObject.data();
        entry.sessionObject = nullptr;
        if (!synchronous) {
            obj->deleteLater();
        }
    }
}

void GlobalShortcutsPortal::closeRemoteSession(const QString& sessionHandle)
{
    if (m_client.state() != PhosphorIpc::IpcClient::State::Connected || sessionHandle.isEmpty()) {
        return;
    }
    m_client.call(QStringLiteral("shortcuts"), QStringLiteral("closeSession"), QJsonArray{sessionHandle},
                  [sessionHandle](const PhosphorIpc::IpcReply& reply) {
                      if (reply.isError()) {
                          qCDebug(lcGlobalShortcutsPortal)
                              << "shortcuts.closeSession failed for" << sessionHandle << ":" << reply.errorCode;
                      }
                  });
}

void GlobalShortcutsPortal::abortPendingForSession(const QString& sessionHandle)
{
    std::vector<PendingRequest> aborted;
    for (auto it = m_pendingRequests.begin(); it != m_pendingRequests.end();) {
        if (it->sessionHandle == sessionHandle) {
            aborted.push_back(std::move(*it));
            it = m_pendingRequests.erase(it);
        } else {
            ++it;
        }
    }
    for (PendingRequest& req : aborted) {
        cleanupPendingRequest(req, false);
        sendPortalReply(req.message, 2u);
        unwatchPeerIfUnused(req.ownerService);
    }
}

void GlobalShortcutsPortal::clearAll(bool emitClosedSignals, bool closeRemote, bool synchronous, bool emitQtSignals)
{
    const QPointer<GlobalShortcutsPortal> guard(this);

    abortConfigureLoad(true, QDBusError::Failed, QStringLiteral("Global shortcuts portal disconnected"), synchronous);

    const bool hadConfigureOpen = m_configureOpen;
    const bool hadConfigureDrafts = !m_configureDrafts.empty();
    const bool hadConfigureError = !m_configureError.isEmpty();
    closeConfigureDialog(false);

    auto pending = std::move(m_pendingRequests);
    m_pendingRequests.clear();

    const bool hadSessions = !m_sessions.empty();
    auto sessions = std::move(m_sessions);
    m_sessions.clear();

    for (const QString& peer : std::as_const(m_watchedPeers)) {
        m_serviceWatcher.removeWatchedService(peer);
    }
    m_watchedPeers.clear();

    for (PendingRequest& req : pending) {
        if (!guard && !synchronous) {
            return;
        }
        cleanupPendingRequest(req, synchronous);
        sendPortalReply(req.message, 2u);
    }
    for (ActiveSession& entry : sessions) {
        if (!guard && !synchronous) {
            return;
        }
        const QString sessionHandle = entry.sessionHandle;
        closeSessionEntry(entry, emitClosedSignals, synchronous);
        if (closeRemote) {
            closeRemoteSession(sessionHandle);
        }
    }

    if (emitQtSignals && hadConfigureOpen && guard) {
        Q_EMIT configureStateChanged();
    }
    if (emitQtSignals && hadConfigureDrafts && guard) {
        Q_EMIT configureShortcutsChanged();
    }
    if (emitQtSignals && hadConfigureError && guard) {
        Q_EMIT configureErrorChanged();
    }
    if (emitQtSignals && hadSessions && guard) {
        Q_EMIT sessionCountChanged();
    }
}

} // namespace PhosphorShellApp
