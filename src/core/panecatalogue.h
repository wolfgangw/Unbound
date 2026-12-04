// SPDX-License-Identifier: MIT
#ifndef UNBOUND_PANECATALOGUE_H
#define UNBOUND_PANECATALOGUE_H
#include <QMap>
#include <QStringList>
#include <QVector>
namespace Unbound {
// Resolve metadata is shared by every backend. Adding a page/pane here feeds
// discovery, decoration and persistence; specialized layout adapters stay in core.
namespace PaneCatalogue {
enum class Page { Edit, Color, Fairlight, Media, Cut, Fusion, Deliver };
enum class Kind { Sidebar, Viewer, NativeWindow };
enum class Header { None, MediaPool, MediaStorage, CloneTool, MediaViewer, MediaAudio, SoundLibrary, Keyframes, Effects, Index,
    Inspector, Metadata, Mixer, Nodes, Gallery, Luts, Groups, Adr, TimelineCorner, ClipsGutter, ColorViewer, ColorControl };
struct PageDescriptor {
    Page id;
    QString objectName, label, legacyName, paneRoot, settingsPrefix;
    QString togglePrefix;
    QStringList toggleSuffixes;
    bool supported;
    QString auxiliaryWindow;
};
inline const QVector<PageDescriptor> &pages() {
    static const QVector<PageDescriptor> entries={
        {Page::Edit,"WStackPage_Conform","Edit","edit","frameEditPageWidgetsContainer","","btnEditToggle",{"InSSM","InDSM","InEFTM"},true,"UiEditPanelAux"},
        {Page::Color,"WStackPage_Color","Color","color","WStackPage_Color","Color/","",{"","InDSM"},true,"UiColorPanelAux"},
        {Page::Fairlight,"WStackPage_Audio","Fairlight","fairlight","WStackPage_Audio","Audio/","btnAudioPanel",{"InSSM","InDSM"},true,"UiAudioPanelAux"},
        {Page::Media,"WStackPage_Browse","Media","media","WStackPage_Browse","Media/","btnMediaToggle",{""},true,"UiMediaPanelAux"},
        {Page::Cut,"WStackPage_Cut","Cut","cut","WStackPage_Cut","Cut/","",{},false},
        {Page::Fusion,"WStackPage_Fusion","Fusion","fusion","WStackPage_Fusion","Fusion/","",{},false},
        {Page::Deliver,"WStackPage_Deliver","Deliver","deliver","WStackPage_Deliver","Deliver/","",{},false}
    };
    return entries;
}
inline const PageDescriptor &page(Page id) {
    for(const auto &entry:pages()) if(entry.id==id) return entry;
    Q_UNREACHABLE();
}
// Lower Color tools retain their native stack slots. Header identity includes
// its immediate owner so nested controls with generic names cannot match.
struct ColorControlDescriptor {
    QString objectName,label,scope,header,headerOwner,anchor,selector;
    bool wholeLayout=false;
    QString retainedContainer; // Native tool lookup must still find this object in its stack slot.
    bool selectOnFloatingInput=false; // Viewer gestures or zone previews require native tool selection.
};
inline const QVector<ColorControlDescriptor> &colorControls() {
    static const QVector<ColorControlDescriptor> entries={
        {"cameraRawTab","Camera Raw","UiPrimaryWidgetContainer","cameraRawHeader","cameraRawTab","m_RefreshPushBtn","btnScene",true},
        {"colorMatchTab","Color Match","UiPrimaryWidgetContainer","frameHeader","frameBackground","btnMenu","btnColorMatch",false},
        {"colorWheelsTab","Color Wheels","UiPrimaryWidgetContainer","colorWheelTopFrame","colorWheelsMainContainer","","btnColorWheels",false},
        {"colorHDRTab","HDR","UiPrimaryWidgetContainer","colorWheelTopFrame","colorHDRTab","btnOptionsMenu","btnHdr",true,"",true},
        {"maskingTab","RGB Mixer","UiPrimaryWidgetContainer","frameHeader","frame","","btnMasking",false},
        {"motionEffectsTab","Motion Effects","UiPrimaryWidgetContainer","frameMotionEffectsHeader","frame","","btnMotionEffects",false},
        {"curvesTab","Curves","UiSecWidgetContainer","frameTop","curvesTabWidget","","btnCurves",false},
        {"colorSlice","ColorSlice","UiSecWidgetContainer","frameTopBar","colorSliceWidget","","btnColorSlice",false},
        {"colorMapperTab","Color Warper","UiSecWidgetContainer","frameTop","colorMapperTabWidget","","btnColorMapper",false},
        {"qualTab","Qualifier","UiSecWidgetContainer","frameTop","qualTabWidget","","btnQualifier",false,"qualTabWidget",true},
        {"windowTab","Window","UiSecWidgetContainer","secWindowTopFrame","windowWidget","btnResetMenu","btnWindow",false,"windowWidget",true},
        {"trackerTab","Tracker","UiSecWidgetContainer","frameTrackingHeader","trackerWidget","btnContextMenu","btnTracker",false,"trackerWidget",true},
        {"personMaskTab","Magic Mask","UiSecWidgetContainer","secWindowTopFrame","personMaskTabWidget","btnResetMenu","btnPersonMask",false,"personMaskTabWidget",true},
        {"blurTab","Blur","UiSecWidgetContainer","headerFrame","frame","","btnBlur",false},
        {"keyTab","Key","UiSecWidgetContainer","m_KeyHeaderFrame","keyWidget","","btnKey",false,"keyWidget"},
        {"sizingTab","Sizing","UiSecWidgetContainer","sizingTopFrame","sizingWidget","btnResetMenu","btnSizing",false,"sizingWidget"},
        {"tab3D","3D","UiSecWidgetContainer","m_FrameTitle3D","stereoWidget","m_ButtonTiltleBar","btn3D",false},
        {"keyframesWidgetContainer","Keyframes","UiMarkTimelineContainer","frameHeader","keyframesWidget","","btnKeyframes",false},
        {"scopesWidget","Scopes","UiMarkTimelineContainer","headerFrame","UiWaveformViewerItem","btnWaveformViewerItemOptions","btnScopes",false},
        {"infoWidgetContainer","Info","UiMarkTimelineContainer","frameTitle","infoWidget","","btnInfo",false},
    };
    return entries;
}
inline const ColorControlDescriptor *colorControl(const QString &name) {
    if(name.isEmpty()) return nullptr;
    for(const auto &entry:colorControls()) if(entry.objectName==name) return &entry;
    return nullptr;
}
// Only these native, already-eliding labels may ignore their full-text width
// hint while floating. Scope keeps repeated generic label names unambiguous.
struct ElidingLabelDescriptor { QString pane,scope,label; };
inline const QVector<ElidingLabelDescriptor> &elidingLabels() {
    static const QVector<ElidingLabelDescriptor> entries={
        {"frameEditPageInspector","frameEffectsWidgetsTitle","labelTitle"},
        {"frameInspectorContainer","frameEffectsWidgetsTitle","labelTitle"},
        {"frameEditPageMetadata","frameClipInfoTop","lblMetadataFileName"},
        {"frameEditPageMetadata","framePhotoInfoTop","lblMetadataPhotoFileName"},
        {"frameMediaPageInspector","frameEffectsWidgetsTitle","labelTitle"},
        {"frameMediaPageMetadataWidget","frameClipInfoTop","lblMetadataFileName"},
        {"frameMediaPageMetadataWidget","framePhotoInfoTop","lblMetadataPhotoFileName"},
    };
    return entries;
}
struct PaneDescriptor {
    QString objectName, label;
    Page page;
    QString toggleName, legacyName;
    Header header;
    bool initializeBeforeRestore;
    Kind kind=Kind::Sidebar;
    QString additionalDragHeader;
    QString nativeVisibilityAction;
    QString alternateToggleName; // Some Dual Screen toolbars use a different button name.
    QString settingsKey() const { return PaneCatalogue::page(page).settingsPrefix+objectName; }
    QStringList toggleNames() const {
        QStringList names;
        if(toggleName.isEmpty()) return names;
        const auto &owner=PaneCatalogue::page(page);
        for(const auto &suffix:owner.toggleSuffixes) names.append(owner.togglePrefix+toggleName+suffix);
        if(!alternateToggleName.isEmpty()) names.append(alternateToggleName);
        return names;
    }
    bool preserveNativeLayout() const { const auto control=colorControl(objectName); return page==Page::Color && !(control && control->wholeLayout); }
    bool needsActivationBridge() const {
        // Native command contexts confirmed by docked/floating comparisons.
        // Local text input alone does not justify adding an activation bridge.
        return header==Header::MediaPool || header==Header::SoundLibrary
            || header==Header::MediaViewer || header==Header::MediaAudio
            || (page==Page::Edit && header==Header::Keyframes)
            || (page==Page::Color && (header==Header::Nodes || header==Header::Gallery
                || header==Header::TimelineCorner || objectName==QLatin1String("keyframesWidgetContainer")));
    }
    bool requireNativeHeader() const { return page==Page::Media || page==Page::Fairlight || (header==Header::ClipsGutter || header==Header::ColorViewer || header==Header::ColorControl); }
    bool serializeInitialization() const {
        // Right-sidebar selectors can deselect each other while their native
        // initialization is queued. Detach one before opening the next.
        return page==Page::Color || page==Page::Fairlight
            || (page==Page::Edit && (header==Header::Inspector || header==Header::Metadata))
            || (page==Page::Media && (header==Header::Inspector || header==Header::Metadata || header==Header::MediaAudio));
    }
};
inline const QVector<PaneDescriptor> &panes() {
    static const QVector<PaneDescriptor> entries=[] { QVector<PaneDescriptor> result={
        {"frameMediaPageMediaStorage","Media Storage",Page::Media,"MediaLibraryVisibility","",Header::MediaStorage,true,Kind::Sidebar,"","","btnMediaToggleMediaLibrary"},
        {"frameMediaPageCloneTool","Clone Tool",Page::Media,"CloneToolVisibility","",Header::CloneTool,true},
        {"frameMediaPageVideoPlayers","Viewer",Page::Media,"","",Header::MediaViewer,false},
        {"frameMediaPageAudioWidgets","Audio",Page::Media,"AudioPanelVisibility","",Header::MediaAudio,true,Kind::Sidebar,"","","btnMediaToggleAudioPanelVisibilityDSM"},
        {"frameMediaPageMediaPool","Media Pool",Page::Media,"","",Header::MediaPool,false},
        {"frameMediaPageInspector","Inspector",Page::Media,"InspectorVisibility","",Header::Inspector,true,Kind::Sidebar,"","","btnMediaToggleInspectorPanelVisibilityDSM"},
        {"frameMediaPageMetadataWidget","Metadata",Page::Media,"MetadataVisibility","",Header::Metadata,true,Kind::Sidebar,"","","btnMediaToggleMetadataPanelVisibilityDSM"},
        {"frameEditPageMediaPool","Media Pool",Page::Edit,"MediaPool","mediaPool",Header::MediaPool,false},
        {"frameEditPageSoundLibrary","Sound Library",Page::Edit,"SoundLibrary","soundLibrary",Header::SoundLibrary,false},
        {"frameEditPageKeyframeEditor","Keyframe Editor",Page::Edit,"KeyframeEditor","keyframeEditor",Header::Keyframes,false},
        {"frameEditPageEffectsLibrary","Effects",Page::Edit,"EffectsLibrary","effects",Header::Effects,false},
        {"frameEditPageEditIndex","Edit Index",Page::Edit,"EditIndex","editIndex",Header::Index,false,Kind::Sidebar,"frameEditPageIndexTabContainer"},
        {"frameEditPageInspector","Inspector",Page::Edit,"Inspector","inspector",Header::Inspector,true},
        {"frameEditPageMetadata","Metadata",Page::Edit,"Metadata","metadata",Header::Metadata,true},
        {"frameEditAudioMeter","Mixer",Page::Edit,"Mixer","mixer",Header::Mixer,true},
        {"UiWaveformWindow","Scopes",Page::Edit,"","",Header::None,false,Kind::NativeWindow,"","workspaceVideoScopesToggle"},
        {"UiWaveformWindow","Scopes",Page::Media,"","",Header::None,false,Kind::NativeWindow,"","workspaceVideoScopesToggle"},
        {"m_pFrameNodeGraph","Nodes",Page::Color,"btnColorToggleNodeGraph","nodes",Header::Nodes,true},
        {"m_pWidgetGallery","Gallery",Page::Color,"btnColorToggleGallery","gallery",Header::Gallery,true},
        {"m_pWidgetLutBrowser","LUTs",Page::Color,"btnColorToggleLutsBrowser","luts",Header::Luts,true},
        {"m_pWidgetMediaPool","Media Pool",Page::Color,"btnColorToggleMediaPool","mediaPool",Header::MediaPool,true},
        {"m_pFrameOFXPlugin","Effects",Page::Color,"btnColorToggleOpenFX","",Header::Effects,true},
        {"timelineFrame","Timeline",Page::Color,"btnColorToggleTimeline","",Header::TimelineCorner,true},
        {"m_pFramePlayer","Viewer",Page::Color,"","",Header::ColorViewer,false,Kind::Sidebar,"framePlayerStatusPrimary"},
        {"m_pLightBox","Clips",Page::Color,"btnToggleTimelineClips","",Header::ClipsGutter,false},
        {"frameAudioPanelMediaPoolContainer","Media Pool",Page::Fairlight,"MediaPool","",Header::MediaPool,true},
        {"frameAudioPanelEffectsLibraryContainer","Effects",Page::Fairlight,"EffectsLibrary","",Header::Effects,true},
        {"frameAudioPanelIndexContainer","Index",Page::Fairlight,"Index","",Header::Index,true,Kind::Sidebar,"frameAudioPageIndexTabContainer"},
        {"frameAudioPanelGroupsContainer","Groups",Page::Fairlight,"Groups","",Header::Groups,true},
        {"frameAudioPanelSoundLibraryContainer","Sound Library",Page::Fairlight,"SoundLibrary","",Header::SoundLibrary,true},
        {"frameAudioPanelAdrContainer","ADR",Page::Fairlight,"Adr","",Header::Adr,true},
        {"frameTimelineMixerContainer","Mixer",Page::Fairlight,"Mixer","",Header::Mixer,true},
        {"frameMetadataContainer","Metadata",Page::Fairlight,"Metadata","",Header::Metadata,true},
        {"frameInspectorContainer","Inspector",Page::Fairlight,"Inspector","",Header::Inspector,true},
        {"widgetEditTimelinePlayer","Program Viewer",Page::Edit,"","",Header::None,false,Kind::Viewer},
        {"stackedEditSourceOfflinePlayers","Source Viewer",Page::Edit,"","",Header::None,false,Kind::Viewer}
    };
    for(const auto &control:colorControls()) result.append({control.objectName,control.label,Page::Color,"","",Header::ColorControl,false});
    return result; }();
    return entries;
}
inline const PaneDescriptor *find(const QString &objectName,const QString &pageName={}) {
    if(objectName.isEmpty()) return nullptr;
    for(const auto &entry:panes()) if(entry.objectName==objectName
        && (pageName.isEmpty() || page(entry.page).objectName==pageName)) return &entry;
    return nullptr;
}
inline const PaneDescriptor *findSettingsKey(const QString &key) {
    if(key.isEmpty()) return nullptr;
    for(const auto &entry:panes()) if(entry.settingsKey()==key) return &entry;
    return nullptr;
}
inline QMap<QString,QString> sidebarNames() {
    QMap<QString,QString> names;
    for(const auto &entry:panes()) if(entry.kind==Kind::Sidebar) names.insert(entry.objectName,entry.label);
    return names;
}
inline QString pageForRoot(const QString &name) {
    if(name.isEmpty()) return {};
    for(const auto &entry:pages())
        if(entry.supported && (entry.objectName==name || entry.paneRoot==name)) return entry.objectName;
    return {};
}
inline bool matchesActionlessHeader(Header header,const QString &name,const QString &parent) {
    return header==Header::Metadata && name=="frameMetadataTop" && parent=="emptyClipView";
}
inline bool matchesHeader(Header header,const QString &name,const QString &parent,const QString &grandparent) {
    switch(header) {
    case Header::MediaPool: return name=="btnMediaPoolOptions" && parent=="frameMediaPoolTitleBarTop";
    case Header::MediaStorage: return name=="btnOptions" && parent=="frameMediaStorageTitleBarTop";
    case Header::CloneTool: return name=="m_btnOptions" && parent=="cloneToolWidgetTopBar";
    case Header::MediaViewer: return name=="btnOptions" && parent=="rightFrame" && grandparent=="framePlayerTime";
    case Header::MediaAudio: return name=="btnOptions" && parent=="frameMediaPageAudioWidgetsTop";
    case Header::Inspector: return name=="btnTitleOptions" && parent=="frameEffectsWidgetsTitle";
    case Header::Mixer: return name=="btnAudioMixerOptions" && (parent=="frameOptions" || parent=="frameHeaderContainer");
    case Header::Effects: return (name=="btnOptions" && parent=="frameEffectTopBar")
        || (name=="btnOFXPoolOptions" && parent=="frameTopRight" && grandparent=="frameOFXTitle");
    case Header::SoundLibrary: return name=="m_BtnDisplayOptions" && parent=="frameMenu";
    case Header::Keyframes: return name=="btnCurveSettingsOptions" && parent=="keyframeToolbarButtons";
    case Header::Index: return (name=="btnEdlOptions" && parent=="frameEDLTopBar")
        || (name=="m_BtnMenu" && (parent=="frameTitlebar" || parent=="frameHeaderTitle"));
    case Header::Metadata: return name=="btnPresetsSelector" && parent=="frameMetadataTop";
    case Header::Luts: return name=="btnOptions" && parent=="frameLutBrowserTitleBarTop";
    case Header::Gallery: return name=="btnOptions" && parent=="frameTopColorGallery";
    case Header::Nodes: return name=="btnOptions" && parent=="rightFrame" && grandparent=="m_NGHeaderFrame";
    case Header::Groups: return name=="m_BtnMenu" && parent=="frameHeaderTitle";
    case Header::Adr: return name=="optionsBtn" && parent=="headerFrame";
    case Header::ColorViewer: return name=="btnOptions" && parent=="framePlayerTitleRight" && grandparent=="framePlayerStatusPrimary";
    case Header::ColorControl: return false;
    case Header::None: return false;
    case Header::TimelineCorner: return false;
    case Header::ClipsGutter: return false;
    }
    return false;
}
} // namespace PaneCatalogue
} // namespace Unbound
#endif
