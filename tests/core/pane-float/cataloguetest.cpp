// SPDX-License-Identifier: MIT
#include "appeventhub.h"
#include "panecatalogue.h"
#include "panesettings.h"
#include "layoutadapter.h"
#include <QTemporaryDir>
#include <QSet>
using LayoutTest::require;
void testPaneCatalogue() {
    using namespace Unbound;
    QTemporaryDir directory;
    PaneSettings settings(directory.filePath("catalogue.json"));
    QSet<QString> names,keys,toggles;
    for(const auto &pane:PaneCatalogue::panes()) {
        const auto &page=PaneCatalogue::page(pane.page);
        if(pane.kind!=PaneCatalogue::Kind::NativeWindow) {
            require(!names.contains(pane.objectName),"Duplicate pane discovery name");
            names.insert(pane.objectName);
        }
        require(PaneCatalogue::find(pane.objectName,page.objectName)==&pane && !keys.contains(pane.settingsKey()),
            "Ambiguous page or settings identity in catalogue");
        keys.insert(pane.settingsKey());
        require(page.supported && !pane.label.isEmpty(),"Pane registered without supported page or label");
        require(PaneCatalogue::pageForRoot(page.paneRoot)==page.objectName,"Pane discovery root belongs to another page");
        require(PaneSettings::pageForPane(pane.settingsKey())==page.objectName,"Pane is not persisted on its discovery page");
        for(const auto &toggle:pane.toggleNames()) {
            require(!toggles.contains(toggle),"Native toggle is ambiguously assigned to multiple panes"); toggles.insert(toggle);
        }
        require(settings.saveFloating(pane.settingsKey(),true).isEmpty(),"Cannot save registered pane");
        require(settings.saveToggle(pane.settingsKey(),false).isEmpty(),"Cannot save registered pane toggle");
    }
    PaneSettings reloaded(directory.filePath("catalogue.json"));
    for(const auto &pane:PaneCatalogue::panes())
        require(reloaded.floating(pane.settingsKey()) && reloaded.hasToggle(pane.settingsKey()) && !reloaded.toggle(pane.settingsKey()),
            "Registered pane did not roundtrip through shared persistence");
    for(const auto &invalid:{"Audio/frameAudioPanelMetersContainer","Color/m_pWidgetClips","Color/m_pWidgetLightBox",
            "frameAudioPanelGroupsContainer","Audio/frameEditPageMediaPool","Fusion/unknown"})
        require(PaneSettings::pageForPane(invalid).isEmpty(),"Unsupported or incorrectly namespaced pane was accepted");

    // Historical v4 fixture is independent of the catalogue: moving/renaming
    // catalogue rows must never drop or move users' existing saved panes.
    const QByteArray v4=R"({"version":4,"pages":{
        "edit":{"panes":{"mediaPool":{"floating":true},"mixer":{"floating":true},
            "inspector":{"floating":true},"metadata":{"floating":true},"effects":{"floating":true},
            "soundLibrary":{"floating":true},"keyframeEditor":{"floating":true},"editIndex":{"floating":true}}},
        "color":{"panes":{"nodes":{"floating":true},"gallery":{"floating":true},
            "luts":{"floating":true},"mediaPool":{"floating":true}}}}})";
    const auto path=directory.filePath("legacy.json");
    QFile file(path); require(file.open(QIODevice::WriteOnly),"Cannot seed legacy catalogue fixture"); file.write(v4); file.close();
    PaneSettings migrated(path);
    require(migrated.readError().isEmpty(),"Catalogue migration failed");
    const QStringList edit={"frameEditPageMediaPool","frameEditAudioMeter","frameEditPageInspector","frameEditPageMetadata",
        "frameEditPageEffectsLibrary","frameEditPageSoundLibrary","frameEditPageKeyframeEditor","frameEditPageEditIndex"};
    const QStringList color={"m_pFrameNodeGraph","m_pWidgetGallery","m_pWidgetLutBrowser","m_pWidgetMediaPool"};
    require(migrated.pageConfiguration("WStackPage_Conform").value("panes").toObject().size()==edit.size()
        && migrated.pageConfiguration("WStackPage_Color").value("panes").toObject().size()==color.size(),
        "Catalogue migration lost or invented legacy panes");
    for(const auto &name:edit) require(migrated.floating(name),"Legacy Edit key changed");
    for(const auto &name:color) require(migrated.floating("Color/"+name),"Legacy Color key changed");
    require(PaneSettings::pageForPane("Audio/frameAudioPanelGroupsContainer")=="WStackPage_Audio"
        && PaneSettings::pageForPane("widgetEditTimelinePlayer")=="WStackPage_Conform"
        && PaneSettings::pageForPane("stackedEditSourceOfflinePlayers")=="WStackPage_Conform",
        "Fairlight or viewer compatibility keys changed");
    require(PaneCatalogue::find("frameEditPageMediaPool")->toggleNames()==QStringList{
        "btnEditToggleMediaPoolInSSM","btnEditToggleMediaPoolInDSM","btnEditToggleMediaPoolInEFTM"}
        && PaneCatalogue::find("m_pWidgetGallery")->toggleNames()==QStringList{"btnColorToggleGallery","btnColorToggleGalleryInDSM"}
        && PaneCatalogue::find("frameAudioPanelGroupsContainer")->toggleNames()==QStringList{"btnAudioPanelGroupsInSSM","btnAudioPanelGroupsInDSM"},
        "Native selector variants changed");
    require(PaneCatalogue::find("frameMediaPageAudioWidgets")->serializeInitialization()
        && PaneCatalogue::find("frameMediaPageInspector")->serializeInitialization()
        && PaneCatalogue::find("frameMediaPageMetadataWidget")->serializeInitialization(),
        "Media right-sidebar panels must serialize lazy native initialization");
    {
        PaneSettings batched(directory.filePath("batched.json"));
        {
            PaneSettings::Batch outer(batched);
            {
                PaneSettings::Batch inner(batched);
                require(batched.saveFloating("frameEditPageMediaPool",true).isEmpty()
                    && batched.saveToggle("frameEditPageMediaPool",false).isEmpty()
                    && batched.saveFloating("frameEditPageInspector",true).isEmpty(),
                    "Batched settings updates failed");
                require(inner.commit().isEmpty() && batched.writeCount()==0,
                    "Inner settings batch flushed to disk before the outer batch ended");
            }
            require(batched.writeCount()==0,"Nested settings batch wrote before outer commit");
            require(outer.commit().isEmpty() && batched.writeCount()==1,
                "Outer settings batch did not coalesce mutations into a single disk write");
        }
        {
            PaneSettings::Batch noop(batched);
            require(batched.saveFloating("frameEditPageMediaPool",false).isEmpty()
                && batched.saveFloating("frameEditPageMediaPool",true).isEmpty()
                && noop.commit().isEmpty() && batched.writeCount()==1,
                "Cancelling mutations inside a settings batch still wrote to disk");
        }
        PaneSettings persisted(directory.filePath("batched.json"));
        require(persisted.floating("frameEditPageMediaPool") && !persisted.toggle("frameEditPageMediaPool")
            && persisted.floating("frameEditPageInspector"),
            "Batched settings did not persist cleanly");
    }
    {
        struct HubProbe final : QObject {
            std::function<bool(QObject *,QEvent *)> onEvent;
            AppEventSubscription sub;
            bool eventFilter(QObject *o,QEvent *e) override { return onEvent ? onEvent(o,e) : false; }
        };
        QObject target;
        QStringList order;
        const auto customType=static_cast<QEvent::Type>(QEvent::registerEventType());
        HubProbe first,second;
        first.onEvent=[&](QObject *,QEvent *) { order.append("first"); return false; };
        second.onEvent=[&](QObject *,QEvent *) {
            order.append("second");
            first.sub.unsubscribe(); // Reentrant unsubscribe must skip the earlier subscriber.
            return false;
        };
        first.sub.subscribe(&first,{customType});
        second.sub.subscribe(&second,{customType});
        require(AppEventHub::subscriberCount(customType)==2
            && AppEventHub::subscriberCount(QEvent::Paint)==0
            && AppEventHub::subscriberCount(QEvent::MouseMove)==0,
            "AppEventHub subscriber counts did not isolate event types");
        QEvent ev(customType);
        QCoreApplication::sendEvent(&target,&ev);
        require(order==QStringList{"second"} && AppEventHub::subscriberCount(customType)==1,
            "AppEventHub did not dispatch LIFO or honor reentrant unsubscription");
        second.sub.unsubscribe();
        require(AppEventHub::subscriberCount(customType)==0,
            "AppEventHub retained a subscriber after unsubscribe");
    }
    std::puts("PASS: shared pane identities, selector uniqueness, persistence roundtrip and legacy key compatibility");
}
