// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ShellChrome.h"

#include "PlacementSettings.h"

#include <PhosphorPaths/SuiteDirectories.h>
#include <PhosphorSurface/DecorationProfile.h>
#include <PhosphorSurface/SurfaceChainCompose.h>
#include <PhosphorSurface/SurfacePackLocation.h>
#include <PhosphorSurface/SurfaceShaderEffect.h>
#include <PhosphorSurface/SurfaceThemeResolve.h>
#include <PhosphorTheme/PaletteStore.h>
#include <PhosphorTheme/ShellPalette.h>

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QStandardPaths>

#include <algorithm>

Q_LOGGING_CATEGORY(lcShellChrome, "phosphorshell.chrome")

namespace PhosphorShellApp {

namespace {

const QString TreeSetting = QStringLiteral("decorationProfileTree");
const QString BlurScaleSetting = QStringLiteral("decorationBlurScaleMultiplier");

QColor tokenOr(const PhosphorTheme::PaletteStore* palette, const QString& name, const QColor& fallback)
{
    if (!palette) {
        return fallback;
    }
    const QColor c = palette->token(name);
    return c.isValid() ? c : fallback;
}

} // namespace

ShellChrome::ShellChrome(PlacementSettings* settings, QObject* parent)
    : ShellChrome(defaultPackSearchPaths(), parent)
{
    connect(settings, &PlacementSettings::ready, this, [this, settings] {
        readSettings(settings);
    });
    connect(settings, &PlacementSettings::changed, this, [this, settings](const QStringList& keys) {
        if (keys.contains(TreeSetting) || keys.contains(BlurScaleSetting)) {
            readSettings(settings);
        }
    });
}

ShellChrome::ShellChrome(const QStringList& packSearchPaths, QObject* parent)
    : QObject(parent)
    , m_registry(std::make_unique<PhosphorSurfaceShaders::SurfaceShaderRegistry>(nullptr))
    , m_presetStore(std::make_unique<PhosphorShaders::ShaderPresetStore>(nullptr))
{
    if (!packSearchPaths.isEmpty()) {
        // Last path is the user's, as the daemon orders them.
        m_registry->setUserPath(packSearchPaths.last());
        m_registry->addSearchPaths(packSearchPaths);
    }

    // The SURFACE family only: that is the one the shell resolves. A family the shell
    // does not consult would still cost a QFileSystemWatcher and a whole-directory
    // re-parse on every preset the user saves, which is the reason every other
    // consumer names its families too.
    m_presetStore->load(userPresetRoot(), {PhosphorShaders::ShaderFamily::Surface});

    // Pack-declared presets live in each pack's metadata.json, which only the pack
    // registry parses, so push what it has now and again on every reload. The
    // projection is the shared `seedPackPresets`, not a local copy.
    const auto seedPresets = [this]() {
        PhosphorShaders::seedPackPresets(m_presetStore->registry(), PhosphorShaders::ShaderFamily::Surface,
                                         m_registry->availableEffects());
    };
    seedPresets();
    connect(m_registry.get(), &PhosphorSurfaceShaders::SurfaceShaderRegistry::effectsChanged, m_presetStore.get(),
            seedPresets);
    // A preset retuned anywhere — this process, the settings app, a text editor — has
    // to move the chrome that is already on screen. `revision` is what every QML
    // binding here re-resolves on.
    connect(&m_presetStore->registry(), &PhosphorShaders::ShaderPresetRegistry::presetsChanged, this,
            [this](PhosphorShaders::ShaderFamily family, const QString&) {
                if (family == PhosphorShaders::ShaderFamily::Surface) {
                    bump();
                }
            });

    // In this constructor, because the other one delegates to it. So a chrome with
    // explicit search paths follows the registry too.
    //
    // The registry watches its directories; a pack installed while the shell runs
    // re-resolves too.
    connect(m_registry.get(), &PhosphorSurfaceShaders::SurfaceShaderRegistry::effectsChanged, this, &ShellChrome::bump);
    // The second tick, and deliberately not folded into bump(): that one also fires on
    // a tree or palette change, where re-baking every stage would be waste. Only a
    // committed rescan can have changed a pack's shader SOURCE, which is the case
    // recomposing the chain misses because the composition comes out identical.
    connect(m_registry.get(), &PhosphorSurfaceShaders::SurfaceShaderRegistry::effectsChanged, this, [this]() {
        ++m_decorationReloadGeneration;
        Q_EMIT decorationReloadGenerationChanged();
    });
}

void ShellChrome::setPalette(PhosphorTheme::PaletteStore* palette)
{
    if (m_palette == palette) {
        return;
    }
    // Signal and slot are both named rather than left as a blanket
    // disconnect(sender, nullptr, this, nullptr). That is a readability choice, NOT a
    // safety one, and it cuts the other way from how it reads: this is a
    // replace-the-borrow setter, so severing EVERY connection to the outgoing store is
    // the correct outcome, and the named form is the one that would leak. PaletteStore
    // declares three signals (paletteChanged, sourcePathChanged, loadError), so a
    // future second connection from this object to a different one of them would
    // survive here where the blanket form would have cleaned it up. Naming both signal
    // and slot does mean a second SLOT on paletteChanged is distinguishable without a
    // stored handle, which is what the daemon's lambda connections need instead.
    if (m_palette) {
        disconnect(m_palette, &PhosphorTheme::PaletteStore::paletteChanged, this, &ShellChrome::bump);
    }
    m_palette = palette;
    if (m_palette) {
        connect(m_palette, &PhosphorTheme::PaletteStore::paletteChanged, this, &ShellChrome::bump);
    }
    bump();
}

ShellChrome::~ShellChrome() = default;

void ShellChrome::setAppearance(const QVariantMap& settings)
{
    if (m_appearance == settings)
        return;
    m_appearance = settings;
    bump();
}

int ShellChrome::revision() const
{
    return m_revision;
}

QObject* ShellChrome::decorationComponent() const
{
    return m_decorationComponent;
}

void ShellChrome::setDecorationComponent(QObject* component)
{
    if (m_decorationComponent == component) {
        return;
    }
    m_decorationComponent = component;
    Q_EMIT decorationComponentChanged();
}

QStringList ShellChrome::defaultPackSearchPaths()
{
    // System dirs lowest priority first, the user dir last and materialized
    // so the loader can watch it. main.cpp sets the subdir before this runs;
    // without one there is nothing to look up.
    const QString packSubdir = PhosphorSurfaceShaders::surfacePackDataSubdir();
    if (packSubdir.isEmpty()) {
        return {};
    }
    QStringList dirs =
        QStandardPaths::locateAll(QStandardPaths::GenericDataLocation, packSubdir, QStandardPaths::LocateDirectory);
    std::reverse(dirs.begin(), dirs.end());
    const QString userDir =
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QLatin1Char('/') + packSubdir;
    if (!dirs.contains(userDir)) {
        dirs.append(userDir);
    }
    QDir().mkpath(userDir);
    return dirs;
}

QString ShellChrome::userPresetRoot()
{
    // The suite's shared preset tree, where every app that draws the same
    // packs keeps the user's presets for them.
    return PhosphorShaders::standardUserPresetRoot(PhosphorPaths::commonDataSubdir(QStringLiteral("shaders/presets")));
}

const PhosphorSurfaceShaders::DecorationProfileTree& ShellChrome::tree() const
{
    return m_tree;
}

bool ShellChrome::setTreeJson(const QString& json)
{
    // A host without a tree is no fault, so this is no warning.
    if (json.trimmed().isEmpty()) {
        qCDebug(lcShellChrome) << "decorationProfileTree is empty; keeping the current tree";
        return false;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isObject()) {
        qCWarning(lcShellChrome) << "decorationProfileTree is not a JSON object; keeping the current tree";
        return false;
    }
    auto tree = PhosphorSurfaceShaders::DecorationProfileTree::fromJson(doc.object());
    if (tree == m_tree) {
        return true;
    }
    m_tree = std::move(tree);
    bump();
    return true;
}

QVariantList ShellChrome::chainFor(const QString& surfacePath) const
{
    QVariantList stages;
    // FLATTENED, like every other surface consumer. `resolve()` walks the tree but does
    // not apply presets, and `effectiveParameters()` below is the post-flatten read —
    // so without this a surface naming a preset rendered without its values, and
    // without the declared-range clamp `resolveParams` applies.
    const PhosphorSurfaceShaders::DecorationProfile& profile = resolvedProfile(surfacePath);
    const QStringList chain = profile.enabledChain();
    if (chain.isEmpty()) {
        return stages;
    }
    const QVariantMap allParams = profile.effectiveParameters();
    // The pack flag resolver's theme: the roles of the appearance, so a pack
    // that asks for the accent gets the accent (the primary role) of the
    // chrome around it.
    PhosphorSurfaceShaders::SurfaceThemeColors theme{
        tokenOr(m_palette, QStringLiteral("primary"), QColor(0x3b, 0x82, 0xf6)),
        tokenOr(m_palette, QStringLiteral("outline"), QColor(0x33, 0x41, 0x55)),
        tokenOr(m_palette, QStringLiteral("surface"), QColor(0x0b, 0x10, 0x20)),
        tokenOr(m_palette, QStringLiteral("on_surface"), QColor(0xe6, 0xed, 0xff)),
    };
    if (!m_appearance.isEmpty()) {
        const auto palette = PhosphorTheme::ShellPalette::fromSettings(m_appearance);
        theme = {palette.accent, palette.outline, palette.surface, palette.text};
    }
    // One silhouette for the whole chain, resolved before any stage is composed.
    // A backdrop pack that squares its bottom corners against the panel edge has
    // to take the border and halo packs with it, or they trace an outline the
    // pane no longer has. See chainRoundBottomCorners.
    const QVariant chainBottomCorners = PhosphorSurfaceShaders::chainRoundBottomCorners(*m_registry, chain, allParams);
    for (const QString& packId : chain) {
        if (!m_registry->hasEffect(packId)) {
            qCDebug(lcShellChrome) << surfacePath << ": pack" << packId << "is not installed; stage skipped";
            continue;
        }
        const PhosphorSurfaceShaders::SurfaceShaderEffect effect = m_registry->effect(packId);
        if (!effect.isValid()) {
            qCDebug(lcShellChrome) << surfacePath << ": pack" << packId << "has no fragment shader; stage skipped";
            continue;
        }
        QVariantMap params = allParams.value(packId).toMap();
        PhosphorSurfaceShaders::resolveThemeParamColors(effect, params, theme);
        // Injected for every stage; a pack that does not declare the control has
        // the key dropped by translateSurfaceParams.
        if (chainBottomCorners.isValid()) {
            params.insert(PhosphorSurfaceShaders::roundBottomCornersParamId(), chainBottomCorners);
        }
        stages.append(PhosphorSurfaceShaders::composeStageMap(effect, params, m_blurScaleMultiplier));
    }
    return stages;
}

double ShellChrome::outerPaddingFor(const QString& surfacePath) const
{
    // Flattened for the same reason chainFor is: a preset can move the very parameter
    // a pack's padding request is computed from, so reading the unflattened map here
    // would size the chrome's margin against values the stages do not draw with.
    const PhosphorSurfaceShaders::DecorationProfile& profile = resolvedProfile(surfacePath);
    const QVariantMap allParams = profile.effectiveParameters();
    double padding = 0.0;
    const QStringList chain = profile.enabledChain();
    for (const QString& packId : chain) {
        // No hasEffect() probe: effect() answers a default-constructed effect for an
        // id the registry does not hold, and that has an empty id so isValid() is
        // already false. With no diagnostic on either arm the probe was a second
        // lookup for the same answer, the shape chainRoundBottomCorners documents.
        const PhosphorSurfaceShaders::SurfaceShaderEffect effect = m_registry->effect(packId);
        if (!effect.isValid()) {
            continue;
        }
        padding = std::max(padding, PhosphorSurfaceShaders::paddingRequest(effect, allParams.value(packId).toMap()));
    }
    return std::clamp(padding, 0.0, static_cast<double>(PhosphorSurfaceShaders::kMaxDecorationOuterPaddingPx));
}

void ShellChrome::readSettings(PlacementSettings* settings)
{
    settings->get(this, {TreeSetting, BlurScaleSetting}, [this, settings](const PhosphorIpc::IpcReply& reply) {
        if (PlacementSettings::isTimeout(reply)) {
            // A busy host still has the values.
            readSettings(settings);
            return;
        }
        const QJsonObject values = reply.result.toObject();
        // While the session is locked, the host leaves the tree out, because it can hold paths. After the unlock,
        // the host tells it as changed.
        if (const QJsonValue tree = values.value(TreeSetting); tree.isString()) {
            setTreeJson(tree.toString());
        }
        if (const QJsonValue scale = values.value(BlurScaleSetting); scale.isDouble()) {
            setBlurScaleMultiplier(scale.toDouble());
        }
    });
}

void ShellChrome::setBlurScaleMultiplier(qreal multiplier)
{
    // The range needs no check here: composeStageMap bounds the product.
    if (!qIsFinite(multiplier) || multiplier <= 0.0 || qFuzzyCompare(m_blurScaleMultiplier + 1.0, multiplier + 1.0)) {
        return;
    }
    m_blurScaleMultiplier = multiplier;
    // The stage maps carry the folded scales, and bump() is the single invalidation point.
    bump();
}

const PhosphorSurfaceShaders::DecorationProfile& ShellChrome::resolvedProfile(const QString& surfacePath) const
{
    const auto it = m_resolvedCache.constFind(surfacePath);
    if (it != m_resolvedCache.constEnd()) {
        return *it;
    }
    // The flatten, for the reason each caller used to state itself: the tree resolve does
    // not apply presets and `effectiveParameters()` is the post-flatten read, so an
    // unflattened profile renders without the preset's values and without the
    // declared-range clamp `resolveParams` applies.
    //
    // The returned reference lives in m_resolvedCache, a QHash, so it is invalidated by
    // the next insert. Callers must finish with it before resolving a DIFFERENT surface
    // path; chainFor and outerPaddingFor each take one profile and never re-enter.
    return *m_resolvedCache.insert(surfacePath,
                                   PhosphorSurfaceShaders::withPresetsResolved(m_tree.resolve(surfacePath),
                                                                               m_presetStore->registry(),
                                                                               PhosphorShaders::ShaderFamily::Surface));
}

void ShellChrome::bump()
{
    // The flattened-profile memo is scoped to one revision, so it goes here rather than at
    // each mutation site: every path that changes a tree, a pack set or a preset ends up
    // calling bump(), which is what makes this the single invalidation point.
    m_resolvedCache.clear();
    ++m_revision;
    Q_EMIT revisionChanged();
}

} // namespace PhosphorShellApp
