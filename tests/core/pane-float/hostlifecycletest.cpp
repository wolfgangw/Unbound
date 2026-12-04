// SPDX-License-Identifier: MIT
#include "sidebarfloatsession.h"
#include "layoutadapter.h"
#include "layoutpendingwork.h"
#include "panepagecontext.h"
#include "panesettings.h"
#include "controller.h"
#include "pagelayoutmenu.h"
#include "mediaworkspaceheight.h"
#include "mainwindowplacement.h"
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QShortcutEvent>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QToolButton>

namespace {
class MediaStorageTestButton : public QToolButton {
public:
    using QToolButton::QToolButton;
    QPointer<QAbstractButton> clone;
protected:
    void checkStateSet() override {
        QToolButton::checkStateSet();
        if(clone && !isChecked()) clone->setChecked(false);
    }
};
}

static void testMediaPlayers(QWidget *media) {
    using LayoutTest::require;
    QWidget viewer(media), audio(media);
    viewer.setObjectName("frameMediaPageVideoPlayers"); viewer.resize(340,200);
    audio.setObjectName("frameMediaPageAudioWidgets"); audio.resize(280,200);
    auto videos=new QStackedWidget;
    (new QVBoxLayout(&viewer))->addWidget(videos);
    auto player=[&](QStackedWidget *stack,const char *name) {
        auto widget=new QWidget;
        widget->setObjectName(name);
        auto bar=new QWidget; bar->setObjectName("framePlayerTime");
        (new QVBoxLayout(widget))->addWidget(bar);
        auto right=new QWidget; right->setObjectName("rightFrame");
        (new QHBoxLayout(bar))->addWidget(right);
        auto options=new QToolButton; options->setObjectName("btnOptions");
        (new QHBoxLayout(right))->addWidget(options);
        stack->addWidget(widget);
        return widget;
    };
    auto source=player(videos,"widgetSourcePlayer");
    auto alternate=player(videos,"widgetVTRPlayer");
    auto audioLayout=new QVBoxLayout(&audio);
    auto audioHeader=new QWidget; audioHeader->setObjectName("frameMediaPageAudioWidgetsTop");
    auto options=new QToolButton; options->setObjectName("btnOptions");
    (new QHBoxLayout(audioHeader))->addWidget(options); audioLayout->addWidget(audioHeader);
    auto waveformButton=new QToolButton; waveformButton->setObjectName("btnMediaToggleAudioWaveformPlayerVisibility");
    audioLayout->addWidget(waveformButton);
    auto audioModes=new QStackedWidget; audioLayout->addWidget(audioModes);
    auto meters=new QWidget; audioModes->addWidget(meters);
    auto waveform=player(audioModes,"widgetWFMPlayer");
    QObject::connect(waveformButton,&QToolButton::clicked,audioModes,[=] { audioModes->setCurrentWidget(waveform); });
    QToolButton audioToggle(media);
    audioToggle.setObjectName("btnMediaToggleAudioPanelVisibility"); audioToggle.setCheckable(true);
    QObject::connect(&audioToggle,&QToolButton::toggled,&audio,&QWidget::setVisible);
    viewer.show(); audio.hide(); audioToggle.show();
    auto viewerFloating=[&] { return videos->window()->objectName()=="unboundFloating_frameMediaPageVideoPlayers"; };
    auto audioFloating=[&] { return audioModes->window()->objectName()=="unboundFloating_frameMediaPageAudioWidgets"; };
    QElapsedTimer restore; restore.start();
    while((!viewerFloating() || !audioFloating()) && restore.elapsed()<3500) LayoutTest::settle();
    require(viewerFloating() && audioFloating() && !audioToggle.isChecked() && audio.isHidden(),
        "Media Viewer and initially closed Audio did not restore into separate hosts");
    auto button=[](QWidget *header) { return header->findChild<QToolButton *>("resolvePaneUndockButton"); };
    require(button(source) && button(alternate) && button(audioHeader) && !button(waveform),
        "Media decoration missed a player header or decorated the waveform as a second Viewer");
    waveformButton->click(); LayoutTest::settle();
    require(waveform->isVisible() && !meters->isVisible() && source->isVisible(),
        "Floating Audio's waveform disrupted the active Media Viewer");
    media->hide(); LayoutTest::settle();
    require(!videos->window()->isVisible() && !audioModes->window()->isVisible(),"Media players survived page departure visibly");
    media->show(); LayoutTest::settle();
    require(waveform->isVisible() && source->isVisible(),"Page return lost a player or changed the Audio mode");
    videos->setCurrentWidget(alternate);
    button(alternate)->click(); LayoutTest::settle();
    require(videos->parentWidget()==&viewer && videos->currentWidget()==alternate && waveform->isVisible() && audioFloating(),
        "Docking from the alternate viewer changed a native player selection or docked Audio");
    button(alternate)->click(); LayoutTest::settle();
    button(audioHeader)->click(); LayoutTest::settle();
    require(viewerFloating() && audio.layout()==audioLayout && audioToggle.isChecked() && waveform->isVisible(),
        "Docking Audio did not restore its selector, layout or waveform independently");
    button(alternate)->click(); LayoutTest::settle();
    require(videos->parentWidget()==&viewer && waveform->isVisible(),"Media Viewer did not return to its original slot");
    std::puts("PASS: independent Media Viewer and Audio hosts, native player stacks, mode controls, page return and docking");
}

static void testMediaRows() {
    using LayoutTest::require;
    QWidget regions;
    regions.resize(800,600);
    QWidget upper(&regions),lower(&regions),divider(&regions);
    divider.setObjectName("row_Splitter");
    const QRect a(0,0,800,400),b(0,401,800,199),seam(0,398,800,6);
    upper.setGeometry(a); lower.setGeometry(b); divider.setGeometry(seam);
    regions.show(); LayoutTest::settle();
    Unbound::MediaRowSpace rows(&regions);
    QWidget *out=&lower;
    auto apply=[&] { rows.reconcile([&](QWidget *w){return w==out;}); };
    apply(); apply();
    require(upper.geometry()==regions.rect() && !regions.rect().intersects(lower.geometry())
        && !regions.rect().intersects(divider.geometry()),"Floating lower row left its placeholder or divider in the workspace");
    out=&upper; apply();
    require(lower.geometry()==regions.rect() && !regions.rect().intersects(upper.geometry()),
        "Docking the lower panel while the upper floats did not reverse the allocation");
    out=nullptr; apply();
    require(upper.geometry()==a && lower.geometry()==b && divider.geometry()==seam,"Docking both lost the native split");
    QWidget adjacent(&regions),columnDivider(&regions);
    upper.resize(300,400); adjacent.setGeometry(301,0,499,400); adjacent.show();
    const QRect columnHandle(298,0,6,b.top());
    columnDivider.setObjectName("column_Splitter"); columnDivider.setGeometry(columnHandle); columnDivider.show();
    out=&lower; apply();
    require(upper.height()==600 && adjacent.height()==600 && columnDivider.height()==600,
        "A row with two docked siblings did not share the reclaimed space");
    out=nullptr; apply();
    require(columnDivider.geometry()==columnHandle && lower.geometry()==b,
        "Dock all lost the column handle's native overlap with the row divider");
    out=&lower; apply();
    require(upper.height()==600 && adjacent.height()==600 && !regions.rect().intersects(lower.geometry()),
        "Restoring the floating lower row after docking all left its placeholder visible");
    QWidget obstruction(&regions); obstruction.setGeometry(500,100,200,450); obstruction.show(); apply();
    require(upper.height()==400 && adjacent.height()==400 && lower.geometry()==b,
        "Reclamation overlapped an occupied region");
    std::puts("PASS: empty Media rows transfer their measured space in either direction and restore the native split");
}

static void testReplacementPageStack() {
    using LayoutTest::require;
    QTemporaryDir dir;
    Unbound::PaneSettings settings(dir.filePath("main.json"));
    QWidget main;
    auto layout=new QVBoxLayout(&main);
    QStackedWidget outgoing, incoming;
    layout->addWidget(&outgoing);
    auto edit=new QWidget; edit->setObjectName("WStackPage_Conform");
    outgoing.addWidget(edit);
    auto media=new QWidget; media->setObjectName("WStackPage_Browse");
    incoming.addWidget(media);
    main.show(); LayoutTest::settle();
    Unbound::MainWindowPlacement placement(settings);
    placement.attach(&main,&outgoing,false);
    outgoing.hide(); outgoing.setParent(nullptr);
    layout->addWidget(&incoming); incoming.show();
    placement.attach(&main,&incoming,false);
    placement.flush();
    require(placement.canCompactMedia() && !settings.geometry("MainWindow/WStackPage_Browse").isEmpty(),
        "Main window placement ignored the replacement Media page stack while the old stack survived");
    require(!settings.geometry("MainWindow/WStackPage_Conform").isEmpty(),
        "Replacing the page stack discarded the outgoing page placement");
}

static void testEmptyMediaWindow() {
    using LayoutTest::require;
    QWidget main;
    auto stack=new QStackedWidget;
    stack->setObjectName("widgetStack_Panel");
    (new QVBoxLayout(&main))->addWidget(stack);
    auto media=new QWidget;
    media->setObjectName("WStackPage_Browse");
    stack->addWidget(media);
    auto other=new QWidget;
    other->setObjectName("WStackPage_Conform");
    other->setMinimumHeight(480); stack->addWidget(other);
    auto layout=new QVBoxLayout(media);
    auto bar=new QWidget; bar->setObjectName("frameMediaTopBarLeft");
    auto selector=new QToolButton; selector->setObjectName("btnMediaToggleCloneToolVisibility");
    auto checkableSelector=new QToolButton; checkableSelector->setObjectName("btnMediaToggleInspectorVisibility");
    checkableSelector->setCheckable(true);
    auto barLayout=new QHBoxLayout(bar);
    barLayout->addWidget(selector); barLayout->addWidget(checkableSelector); layout->addWidget(bar);
    auto regions=new QWidget; layout->addWidget(regions,1);
    QWidget viewer(regions),pool(regions),capture(regions),metadata(regions);
    metadata.setObjectName("frameMediaPageMetadataWidget");
    auto metadataSelector=new QToolButton(bar);
    metadataSelector->setObjectName("btnMediaToggleMetadataVisibility");
    metadataSelector->setCheckable(true);
    barLayout->addWidget(metadataSelector);
    viewer.setObjectName("frameMediaPageVideoPlayers"); pool.setObjectName("frameMediaPageMediaPool");
    capture.hide();
    // Connect Resolve's native click handler before MediaWorkspaceHeight attaches.
    QObject::connect(checkableSelector,&QToolButton::clicked,&capture,[&] {
        if(checkableSelector->isChecked() && regions->height()>0) capture.show();
    });
    main.setMinimumHeight(520); main.resize(800,650); main.show(); LayoutTest::settle();
    const auto full=main.size();
    const int compact=full.height()-regions->height();
    const auto originalPolicy=stack->sizePolicy();
    int savedHeight=0;
    bool poolOut=false;
    QTemporaryDir dir;
    Unbound::PaneSettings settings(dir.filePath("main.json"));
    Unbound::MainWindowPlacement placement(settings);
    placement.attach(&main);
    Unbound::MediaWorkspaceHeight height(regions,stack,media,nullptr);
    height.canShrink=[&] { return placement.canCompactMedia(); };
    placement.normalPlacementRestored=[&] { height.schedule(); };
    height.floating=[&](QWidget *w) { return w==&viewer || w==&metadata || (w==&pool && poolOut); };
    height.expandedHeightChanged=[&](int h) { savedHeight=h; placement.setExpandedHeight(h); };
    QObject::connect(selector,&QToolButton::clicked,&capture,[&] { if(regions->height()>0) capture.show(); });
    height.schedule(); LayoutTest::settle();
    require(main.size()==full,"Media shrank with the Pool still docked");
    poolOut=true; height.schedule(); LayoutTest::settle();
    require(main.height()==compact && main.width()==full.width() && savedHeight==full.height(),
        "Empty Media workspace failed to release desktop height");
    metadataSelector->click();
    require(main.height()==compact,"A floating sidebar's selector expanded the workspace during measurement");
    metadataSelector->setChecked(false);
    // Programmatic click (menu/shortcut without pressed()) must expand before native clicked().
    checkableSelector->click(); LayoutTest::settle();
    require(main.size()==full && capture.isVisible() && savedHeight==0,
        "Programmatic Media selector click failed to expand workspace before native clicked()");
    capture.hide(); checkableSelector->setChecked(false); LayoutTest::settle();
    require(main.height()==compact,"Closing the programmatically opened panel failed to re-compact main");
    // Programmatic setChecked(true) expands synchronously and re-compacts if no panel shows.
    checkableSelector->setChecked(true);
    require(main.height()==full.height(),"Programmatic Media selector toggle did not expand synchronously");
    LayoutTest::settle();
    require(main.height()==compact,"Unused programmatic Media toggle left empty workspace expanded");
    checkableSelector->setChecked(false);
    // A Qt shortcut on a docked selector expands before QAbstractButton handles it;
    // an unconsumed shortcut re-compacts, while an animated shortcut click opens the panel.
    checkableSelector->setShortcut(QKeySequence(Qt::Key_I));
    QShortcutEvent shortcutEvent(QKeySequence(Qt::Key_J),99999);
    QCoreApplication::sendEvent(checkableSelector,&shortcutEvent);
    require(main.height()==full.height(),"Shortcut on a docked Media selector did not expand the workspace");
    LayoutTest::settle();
    require(main.height()==compact,"Unconsumed shortcut event left empty Media workspace expanded");
    checkableSelector->animateClick(10);
    QElapsedTimer shortcutWait; shortcutWait.start();
    while(!capture.isVisible() && shortcutWait.elapsed()<500) LayoutTest::settle();
    require(main.size()==full && capture.isVisible() && savedHeight==0,
        "Animated shortcut activation failed to keep the Media workspace expanded until clicked()");
    capture.hide(); checkableSelector->setChecked(false); LayoutTest::settle();
    require(main.height()==compact,"Closing the shortcut-opened panel failed to re-compact main");
    selector->click(); LayoutTest::settle();
    require(main.size()==full && main.minimumHeight()==520 && stack->sizePolicy()==originalPolicy && savedHeight==0,
        "Opening a native Media panel failed to restore the workspace and its constraints");
    capture.hide(); LayoutTest::settle();
    require(main.height()==compact,"Closing the last native Media panel failed to shrink main");
    placement.refresh(); placement.flush();
    const auto saved=Unbound::placementJson(settings.geometry("MainWindow/WStackPage_Browse"));
    const auto qt=saved.contains("qtFallback") ? saved.value("qtFallback").toObject() : saved;
    require(qt.value("normalClientRect").toObject().value("height").toInt()==full.height(),
        "Compact Media presentation overwrote the expanded layout height");
    // Manually stretching a compact Media window taller must never save a shorter height.
    main.resize(full.width(),full.height()+40); LayoutTest::settle();
    placement.refresh(); placement.flush();
    const auto stretched=Unbound::placementJson(settings.geometry("MainWindow/WStackPage_Browse"));
    const auto stretchedQt=stretched.contains("qtFallback") ? stretched.value("qtFallback").toObject() : stretched;
    require(stretchedQt.value("normalClientRect").toObject().value("height").toInt()==full.height()+40,
        "Expanded-height persistence shrank a manually stretched Media window");
    if(QGuiApplication::platformName()==QLatin1String("windows")) {
        // Reload the saved native placement from a different live height.
        // The intermediate stretch above must not become the new minimum.
        for(const int selectedHeight:{full.height()+20,compact}) {
            main.resize(full.width(),selectedHeight); LayoutTest::settle();
            placement.refresh(); placement.flush();
            main.resize(full.width(),full.height()+40);
            placement.reloadCurrent(); LayoutTest::settle();
            require(main.height()==qMax(selectedHeight,full.height()),
                "Native Media recall kept an earlier stretch instead of the selected height or pre-compaction minimum");
        }
    }
    main.resize(full.width(),compact); LayoutTest::settle();
    if(QGuiApplication::platformName()==QLatin1String("windows")) {
        main.showMaximized(); LayoutTest::settle();
        require(main.height()>compact && main.isMaximized(),"The empty Media window resisted maximizing");
        main.showNormal(); LayoutTest::settle();
        selector->click(); LayoutTest::settle();
        require(main.height()==full.height(),"Maximizing a compact Media window lost its expanded height");
        capture.hide(); LayoutTest::settle();
    }
    stack->setCurrentWidget(other); LayoutTest::settle();
    require(main.size()==full && savedHeight==0,"Compact Media geometry leaked to another page");
    // Entering an empty Media page for the first time (no saved placement) must still compact.
    {
        placement.attach(nullptr);
        QTemporaryDir freshDir;
        Unbound::PaneSettings freshSettings(freshDir.filePath("fresh.json"));
        Unbound::MainWindowPlacement freshPlacement(freshSettings);
        freshPlacement.attach(&main);
        freshPlacement.normalPlacementRestored=[&] { height.schedule(); };
        height.canShrink=[&] { return freshPlacement.canCompactMedia(); };
        height.expandedHeightChanged=[&](int h) { savedHeight=h; freshPlacement.setExpandedHeight(h); };
        stack->setCurrentWidget(media); LayoutTest::settle(); LayoutTest::settle();
        require(main.height()==compact && savedHeight==full.height(),
            "First visit to empty Media without saved placement failed to compact");
        stack->setCurrentWidget(other); LayoutTest::settle();
        height.canShrink={}; height.expandedHeightChanged={};
    }
    std::puts("PASS: empty Media window shrinks to its chrome and expands for docked content and page departure");
}

static void testMediaClone(QWidget *media) {
    using LayoutTest::require;
    auto regions=new QWidget(media);
    regions->resize(1200,260); regions->show();
    auto storage=new MediaStorageTestButton(media);
    storage->setObjectName("btnMediaToggleMediaLibraryVisibility"); storage->setCheckable(true);
    // Toolbar styles also apply to child widgets. Exercise the painted symbol.
    storage->setStyleSheet("QWidget { background-color: #343434; }"
        "QWidget#btnMediaToggleMediaLibraryVisibility > QWidget {"
        " background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #434343, stop:1 #303030);"
        " border: 1px solid #303030; }");
    QPixmap glyph(16,16);
    glyph.fill(Qt::black);
    { QPainter painter(&glyph); painter.fillRect(8,0,8,16,Qt::white); }
    storage->setIcon(QIcon(glyph));
    storage->setIconSize(glyph.size());
    storage->setFixedSize(40,28);
    auto glyphContrast=[storage] {
        QImage image(storage->size(),QImage::Format_RGB32);
        image.fill(Qt::black);
        storage->render(&image);
        const auto center=image.rect().center();
        return qGray(image.pixel(center+QPoint(4,0)))-qGray(image.pixel(center-QPoint(4,0)));
    };
    auto storageSlot=new QWidget(regions); storageSlot->setObjectName("frameMediaPageMediaStorage");
    storageSlot->resize(400,260);
    auto storageHeader=new QWidget; storageHeader->setObjectName("frameMediaStorageTitleBarTop");
    (new QVBoxLayout(storageSlot))->addWidget(storageHeader);
    auto storageOptions=new QToolButton; storageOptions->setObjectName("btnOptions");
    (new QHBoxLayout(storageHeader))->addWidget(storageOptions);
    auto clone=new QToolButton(media);
    storage->clone=clone; // Native state changes can close Clone independently of toggled().
    clone->setObjectName("btnMediaToggleCloneToolVisibility"); clone->setCheckable(true);
    auto slot=new QWidget(regions); slot->setObjectName("frameMediaPageCloneTool"); slot->resize(380,250);
    auto viewer=new QWidget(regions); viewer->setObjectName("frameMediaPageVideoPlayers"); viewer->show();
    auto storageDivider=new QWidget(regions); storageDivider->setObjectName("mediaStorageRightAnchor_Splitter");
    auto cloneDivider=new QWidget(regions); cloneDivider->setObjectName("cloneToolRightAnchor_Splitter");
    auto metadataSlot=new QWidget(regions);
    QToolButton metadataToggle(media); metadataToggle.setCheckable(true); metadataToggle.show();
    int storageWidth=400,metadataChanges=0;
    auto arrange=[&] {
        const int cloneLeft=storage->isChecked() ? storageWidth+1 : 0;
        const int viewerLeft=cloneLeft+(clone->isChecked() ? 381 : 0);
        const int right=regions->width()-(metadataToggle.isChecked()?100:0);
        storageSlot->setGeometry(0,0,storageWidth,250);
        slot->setGeometry(cloneLeft,0,380,250);
        viewer->setGeometry(viewerLeft,0,right-viewerLeft,250);
        storageDivider->setGeometry(storageWidth,0,1,250);
        cloneDivider->setGeometry(viewerLeft-1,0,1,250);
        storageDivider->setVisible(storage->isChecked());
        cloneDivider->setVisible(clone->isChecked());
        metadataSlot->setVisible(metadataToggle.isChecked());
    };
    QObject::connect(&metadataToggle,&QToolButton::toggled,&metadataToggle,[&] { ++metadataChanges; arrange(); });
    auto jobs=new QWidget; jobs->setObjectName("m_CloneToolWidget");
    (new QVBoxLayout(slot))->addWidget(jobs);
    auto header=new QWidget; header->setObjectName("cloneToolWidgetTopBar");
    (new QVBoxLayout(jobs))->addWidget(header);
    auto options=new QToolButton; options->setObjectName("m_btnOptions");
    (new QHBoxLayout(header))->addWidget(options);
    QObject::connect(clone,&QToolButton::toggled,slot,[=](bool open) {
        slot->setVisible(open);
        if(open) storage->setChecked(true); // Resolve leaves Storage open on close.
    });
    QObject::connect(storage,&QToolButton::toggled,storageSlot,[=](bool open) {
        storageSlot->setVisible(open);
        if(!open) clone->setChecked(false); // Closing Storage also closes docked Clone.
    });
    int coupledClicks=0;
    auto watchStorage=QObject::connect(storage,&QToolButton::clicked,slot,[&coupledClicks,clone,storage] {
        // A delivered Storage click can close Clone even if it reports On.
        if(clone->isChecked()) {
            ++coupledClicks;
            clone->setChecked(false);
            storage->setChecked(true);
        }
    });
    QObject::connect(storage,&QToolButton::toggled,&metadataToggle,arrange);
    QObject::connect(clone,&QToolButton::toggled,&metadataToggle,arrange);
    storageSlot->hide(); storage->show(); clone->show(); slot->hide(); LayoutTest::settle();

    auto storageHiddenIndependently=[&] {
        return storageSlot->isHidden() && storage->isChecked() && !Unbound::NativeToggleState::checked(storage)
            && storage->isEnabled() && storage->findChild<QWidget *>("unboundHiddenStorageIndicator");
    };
    require(clone->isChecked() && jobs->isVisible() && storageHiddenIndependently(),
        "Startup did not restore docked Clone with Storage hidden");
    clone->click(); LayoutTest::settle();
    clone->click(); require(storage->isChecked(),"Opening Clone did not open Storage");
    clone->click(); require(!storage->isChecked(),"Closing Clone left borrowed Storage open");
    storage->click(); clone->click(); clone->click();
    require(storage->isChecked(),"Closing Clone hid previously open Storage");
    storage->click(); clone->click(); // Clone opened Storage.
    int cloneChanges=0;
    auto watchClone=QObject::connect(clone,&QAbstractButton::toggled,[&] { ++cloneChanges; });
    auto sendMouse=[&](QEvent::Type type,const QPoint &point,Qt::MouseButton button,Qt::MouseButtons held) {
        QMouseEvent event(type,point,storage->mapToGlobal(point),button,held,Qt::NoModifier);
        QApplication::sendEvent(storage,&event);
    };
    auto clickStorage=[&] {
        sendMouse(QEvent::MouseButtonPress,storage->rect().center(),Qt::LeftButton,Qt::LeftButton);
        sendMouse(QEvent::MouseButtonRelease,storage->rect().center(),Qt::LeftButton,Qt::NoButton);
    };
    sendMouse(QEvent::MouseButtonPress,storage->rect().center(),Qt::LeftButton,Qt::LeftButton);
    sendMouse(QEvent::MouseMove,QPoint(-10,-10),Qt::NoButton,Qt::LeftButton);
    sendMouse(QEvent::MouseButtonRelease,QPoint(-10,-10),Qt::LeftButton,Qt::NoButton);
    require(storage->isChecked() && storageSlot->isVisible() && jobs->isVisible(),"Cancelled Storage press changed the panels");
    const int shownContrast=glyphContrast();
    require(shownContrast>200,"Fixture Storage symbol was not visible before hiding");
    clickStorage();
    LayoutTest::settle();
    require(storageHiddenIndependently() && storageDivider->isHidden()
        && slot->x()==0 && jobs->isVisible() && clone->isChecked() && cloneChanges==0 && coupledClicks==0,
        "Hiding docked Storage closed Clone or kept the Storage column");
    const int hiddenContrast=glyphContrast();
    require(hiddenContrast>shownContrast/3 && hiddenContrast<shownContrast,
        "Hiding Storage must dim the symbol while keeping it readable");
    media->hide(); LayoutTest::settle(); media->show(); LayoutTest::settle();
    require(storageHiddenIndependently() && jobs->isVisible() && cloneChanges==0,
        "Returning to Media lost the independent Storage and Clone state");
    auto layoutButton=header->findChild<QToolButton *>("resolvePaneUndockButton");
    require(layoutButton,"Missing Clone layout button");
    auto openMenu=[&] {
        QContextMenuEvent event(QContextMenuEvent::Mouse,QPoint(2,2),layoutButton->mapToGlobal(QPoint(2,2)));
        QApplication::sendEvent(layoutButton,&event); LayoutTest::settle();
        auto menu=media->window()->findChild<Unbound::PageLayoutMenu *>("unboundLayoutMenu");
        require(menu && menu->isVisible(),"Missing Media layout menu");
        return menu;
    };
    auto menu=openMenu();
    QString savedName,error;
    QElapsedTimer settleLayout; settleLayout.start();
    do { LayoutTest::settle(); error=menu->save(savedName); }
    while(error==Unbound::LayoutCommandGate::busyMessage() && settleLayout.elapsed()<3500);
    require(error.isEmpty(),qPrintable(error));
    menu->dismiss();
    clickStorage(); LayoutTest::settle();
    require(storage->isChecked() && !storage->findChild<QWidget *>("unboundHiddenStorageIndicator")
        && storageSlot->isVisible() && slot->x()==401 && jobs->isVisible() && cloneChanges==0 && coupledClicks==0,
        "Showing docked Storage did not restore its slot on the first click");
    require(glyphContrast()==shownContrast,"Reopening Storage did not restore the native symbol");
    menu=openMenu();
    auto recalls=menu->findChildren<QAbstractButton *>("unboundLayoutRecall");
    auto saved=std::find_if(recalls.begin(),recalls.end(),[&](auto b){return b->text()==savedName;});
    require(saved!=recalls.end(),"Missing saved Clone layout");
    (*saved)->click(); LayoutTest::settle();
    require(storageHiddenIndependently() && jobs->isVisible() && cloneChanges==0,
        "Recalling docked Clone with Storage hidden sent a native Clone close");
    menu->dismiss();
    for(auto type:{QEvent::KeyPress,QEvent::KeyRelease}) {
        QKeyEvent space(type,Qt::Key_Space,Qt::NoModifier);
        QApplication::sendEvent(storage,&space);
    }
    require(storageSlot->isVisible() && cloneChanges==0 && coupledClicks==0,"Space did not reveal only Storage");
    LayoutTest::settle();
    QObject::disconnect(watchClone);
    clone->click();
    require(storage->isChecked(),"Closing Clone overrode the user's newer Storage choice");
    clone->click(); clickStorage(); clone->click(); LayoutTest::settle();
    require(!storage->isChecked() && storageSlot->isHidden() && !clone->isChecked(),
        "Closing Clone reopened explicitly hidden docked Storage");
    storage->click();
    storage->click(); clone->click(); LayoutTest::settle();
    auto undock=header->findChild<QToolButton *>("resolvePaneUndockButton");
    require(undock,"Clone Tool did not acquire its native header button");
    undock->click(); LayoutTest::settle();
    require(!clone->isChecked() && storage->isChecked() && jobs->isVisible()
        && jobs->window()->objectName()=="unboundFloating_frameMediaPageCloneTool",
        "Clone tearoff closed Storage or lost the native jobs widget");
    undock->click(); LayoutTest::settle();
    require(clone->isChecked() && storage->isChecked() && jobs->parentWidget()==slot,
        "Docking Clone did not restore its native content or kept Storage hidden");
    clone->click(); require(!storage->isChecked(),"Docking Clone lost the original Storage choice");
    storage->click(); clone->click(); LayoutTest::settle();
    auto floatStorage=storageHeader->findChild<QToolButton *>("resolvePaneUndockButton");
    require(floatStorage,"Storage did not acquire its native header button");
    floatStorage->click(); LayoutTest::settle();
    require(clone->isChecked() && jobs->isVisible() && jobs->window()==media->window()
        && storageHeader->window()->objectName()=="unboundFloating_frameMediaPageMediaStorage"
        && storage->isChecked() && !Unbound::NativeToggleState::checked(storage),
        "Floating Storage closed docked Clone or persisted its temporary Storage requirement");
    require(storageSlot->isHidden() && storageDivider->isHidden() && slot->x()==0 && slot->width()==380
        && cloneDivider->x()==380 && viewer->geometry()==QRect(381,0,819,250),
        "Floating Storage left an empty column beside docked Clone");
    // Recalling a floating Storage layout while docked Storage is hidden must
    // clear the docked-hidden indicator and state while keeping the column collapsed.
    menu=openMenu();
    QString floatingStorageName;
    settleLayout.restart();
    do { LayoutTest::settle(); error=menu->save(floatingStorageName); }
    while(error==Unbound::LayoutCommandGate::busyMessage() && settleLayout.elapsed()<3500);
    require(error.isEmpty(),qPrintable(error));
    menu->dismiss();
    floatStorage->click(); LayoutTest::settle();
    clickStorage();
    require(storageHiddenIndependently(),"Precondition failed: docked Storage was not hidden before recall");
    auto waitForMediaLayout=[&] {
        auto pending=[&] {
            if(media->window()->property("unboundLayoutCommandsBusy").toBool()) return true;
            for(auto work:Unbound::LayoutPendingWork::registry())
                if(work->pending && work->scope && (work->scope==media->window() || work->scope->isVisible())) return true;
            return false;
        };
        QElapsedTimer deadline; deadline.start();
        do { LayoutTest::settle(); } while(pending() && deadline.elapsed()<3500);
        require(!pending(),"Media layout work did not settle");
    };
    auto recallStorageLayout=[&](const QString &name) {
        auto layoutMenu=openMenu();
        const auto rows=layoutMenu->findChildren<QAbstractButton *>("unboundLayoutRecall");
        auto row=std::find_if(rows.begin(),rows.end(),[&](auto b){return b->text()==name;});
        require(row!=rows.end(),"Missing saved Media Storage layout");
        waitForMediaLayout();
        (*row)->click();
        waitForMediaLayout();
        require((*row)->property("activeLayout").toBool(),"Media Storage layout recall did not take effect");
        layoutMenu->dismiss();
    };
    QPointer<QWidget> indicator=storage->findChild<QWidget *>("unboundHiddenStorageIndicator");
    recallStorageLayout(savedName);
    require(indicator && storageHiddenIndependently(),"Recalling hidden Storage replaced its indicator");
    recallStorageLayout(floatingStorageName);
    require(storageHeader->window()->objectName()=="unboundFloating_frameMediaPageMediaStorage",
        "Recalling floating Storage over docked-hidden Storage did not float Storage");
    require(clone->isChecked() && jobs->isVisible() && jobs->window()==media->window(),
        "Recalling floating Storage over docked-hidden Storage closed docked Clone");
    require(storageSlot->isHidden() && storageDivider->isHidden() && slot->x()==0,
        "Recalling floating Storage over docked-hidden Storage reopened the empty Storage column");
    require(!storage->findChild<QWidget *>("unboundHiddenStorageIndicator")
        && Unbound::MediaStorageSpace::forSlot(storageSlot)
        && !Unbound::MediaStorageSpace::forSlot(storageSlot)->hiddenDocked()
        && glyphContrast()==shownContrast,
        "Recalling floating Storage over docked-hidden Storage left the dimmed indicator or hiddenDocked state");
    regions->resize(1300,260); storageWidth=460; arrange(); LayoutTest::settle();
    require(slot->x()==0 && viewer->geometry()==QRect(381,0,919,250) && storageDivider->isHidden(),
        "Native resize reinstated the empty Storage column");
    // Dragging Clone's divider incrementally from its shifted position must keep
    // Storage collapsed and track the updated native bounds for restoration.
    auto dragCloneDivider=[&](int width) {
        const int viewerRight=viewer->geometry().right();
        slot->resize(width,slot->height());
        cloneDivider->move(slot->geometry().right()+1,cloneDivider->y());
        const int left=cloneDivider->geometry().right()+1;
        viewer->setGeometry(left,viewer->y(),viewerRight-left+1,viewer->height());
        LayoutTest::settle();
    };
    dragCloneDivider(400);
    require(storageSlot->isHidden() && storageDivider->isHidden() && slot->geometry()==QRect(0,0,400,250)
        && cloneDivider->x()==400 && viewer->geometry()==QRect(401,0,899,250),
        "Incremental Clone divider drag reopened the empty Storage column");
    if(auto storageSpace=Unbound::MediaStorageSpace::forSlot(storageSlot)) {
        require(storageSpace->nativeBounds(slot)==QRect(461,0,400,250)
            && storageSpace->nativeBounds(viewer)==QRect(862,0,438,250),
            "Incremental Clone divider drag corrupted native bounds");
    } else require(false,"Missing MediaStorageSpace after Clone divider drag");
    dragCloneDivider(1000);
    require(storageSlot->isHidden() && storageDivider->isHidden() && slot->geometry()==QRect(0,0,1000,250)
        && cloneDivider->x()==1000 && viewer->geometry()==QRect(1001,0,299,250),
        "Widening Clone into reclaimed space discarded the visible split");
    floatStorage->click(); LayoutTest::settle();
    require(storageSlot->isVisible() && slot->geometry()==QRect(461,0,380,250) && cloneDivider->x()==841
        && viewer->geometry()==QRect(842,0,458,250),
        "Redocking Storage after a wide Clone drag did not restore the native split");
    floatStorage->click(); LayoutTest::settle();
    arrange(); LayoutTest::settle();
    metadataToggle.setChecked(true); LayoutTest::settle();
    {
        Unbound::MediaMetadataSpace metadata(metadataSlot,media,&metadataToggle);
        metadata.setExpanded(false); LayoutTest::settle();
        const int changes=metadataChanges;
        arrange(); LayoutTest::settle(); LayoutTest::settle();
        require(metadataChanges==changes && metadataToggle.isChecked() && metadataSlot->isHidden()
            && storageSlot->isHidden() && slot->x()==0 && viewer->geometry()==QRect(381,0,919,250),
            "Media Metadata and Storage competed for the viewer allocation");
        metadata.setExpanded(true);
        require(viewer->geometry()==QRect(381,0,819,250),"Expanding Metadata lost the reclaimed left column");
    }
    clone->click(); LayoutTest::settle();
    require(!storage->isChecked() && storageSlot->isHidden() && storageHeader->isVisible(),
        "Closing Clone did not reclaim the floating Storage placeholder");
    floatStorage->click(); LayoutTest::settle();
    clone->click(); floatStorage->click(); LayoutTest::settle();
    undock->click(); LayoutTest::settle();
    require(!storage->isChecked() && jobs->isVisible() && storageHeader->isVisible(),
        "Floating both Storage and Clone left a docked slot open or hid a host");
    undock->click(); LayoutTest::settle();
    // If docking Storage fails (collapsed slot), recovery must re-collapse the empty column.
    storageWidth=1; arrange();
    floatStorage->click();
    for(int i=0;i<75 && storageHeader->window()->objectName()!="unboundFloating_frameMediaPageMediaStorage";++i)
        LayoutTest::settle();
    require(storageHeader->window()->objectName()=="unboundFloating_frameMediaPageMediaStorage"
        && storageSlot->isHidden() && storageDivider->isHidden() && slot->x()==0
        && storage->isChecked() && !Unbound::NativeToggleState::checked(storage),
        "Failed Storage docking recovery left the empty Storage column open");
    dragCloneDivider(400);
    require(storageSlot->isHidden() && storageDivider->isHidden() && slot->x()==0 && slot->width()==400
        && cloneDivider->x()==400 && viewer->x()==401
        && Unbound::MediaStorageSpace::forSlot(storageSlot)->nativeBounds(viewer).left()==403,
        "Dragging Clone after failed Storage docking lost the split or reopened Storage");
    storageWidth=460; arrange(); LayoutTest::settle();
    floatStorage->click(); LayoutTest::settle();
    require(storageSlot->isVisible() && storageDivider->isVisible() && slot->x()==461
        && viewer->geometry()==QRect(842,0,358,250),
        "Redocking Storage did not restore the latest native column allocation");
    clone->click(); LayoutTest::settle();
    require(storage->isChecked() && storageHeader->window()==media->window(),
        "Closing Clone hid explicitly redocked Storage");
    QObject::disconnect(watchStorage);
    std::puts("PASS: Media Storage space reclamation with docked Clone, Metadata, resize and redocking");
}

void testHostLifecycle() {
    using namespace Unbound;
    using LayoutTest::require;
    testMediaRows();
    testReplacementPageStack();
    testEmptyMediaWindow();
    for(bool retained:{false,true}) {
        QWidget page; page.setObjectName("WStackPage_Color");
        auto pageLayout=new QVBoxLayout(&page);
        auto slot=new QWidget; pageLayout->addWidget(slot);
        auto native=new QVBoxLayout(slot);
        QPointer<QLabel> content=new QLabel("Native content"); native->addWidget(content);
        page.show(); LayoutTest::settle();
        SidebarFloatSession session;
        for(int round=0;round<3;++round) {
            require(session.start(slot,"Fixture",&page,false,false,retained,false).isEmpty(),"Host lifecycle transfer failed");
            QPointer<QWidget> host=session.floatingWindow();
            require(host && content && content->window()==host,"Native content did not enter host");
            require(session.dock().isEmpty(),"Host lifecycle docking failed");
            LayoutTest::settle();
            require(!host && !session.active() && !session.floatingWindow(),"Docked pane retained its empty host");
            require(content && content->parentWidget()==slot && slot->layout()==native,
                "Host destruction lost native content or its original layout");
        }
    }
    std::puts("PASS: repeated docking destroys empty hosts while preserving native content and layout ownership");
}

void testAuxiliaryPageContext() {
    using namespace Unbound;
    using LayoutTest::require;
    // Every supported catalogue entry must resolve identically from either
    // native window, including scoped Color tools and both Edit viewers.
    for(const auto &entry:PaneCatalogue::panes()) {
        const auto &descriptor=PaneCatalogue::page(entry.page);
        QWidget main;
        auto page=new QWidget(&main); page->setObjectName(descriptor.objectName);
        auto root=page;
        if(descriptor.paneRoot!=descriptor.objectName) {
            root=new QWidget(page); root->setObjectName(descriptor.paneRoot);
        }
        QWidget auxiliary; auxiliary.setObjectName(descriptor.auxiliaryWindow);
        auto branch=new QWidget(&auxiliary);
        if(const auto control=PaneCatalogue::colorControl(entry.objectName)) branch->setObjectName(control->scope);
        auto slot=new QWidget(branch); slot->setObjectName(entry.objectName);
        require(panePageContext(slot,&main)==root,"Catalogued auxiliary pane lost its logical page");
        branch->setParent(root);
        require(panePageContext(slot,&main)==root,"Native screen-mode move changed logical page");
        branch->setParent(&auxiliary);
        auxiliary.setObjectName("UnrelatedWindow");
        require(!panePageContext(slot,&main),"Unrelated window was accepted as a native page");
    }
    for(const auto &name:{"frameEditPageMediaPool","frameEditPageEditIndex","m_pWidgetMediaPool","frameAudioPanelIndexContainer","frameMediaPageMediaPool"}) {
        const auto &descriptor=PaneCatalogue::page(PaneCatalogue::find(name)->page);
        QWidget main; main.setObjectName("UiMainWindow"); main.resize(700,500);
        auto page=new QWidget(&main); page->setObjectName(descriptor.objectName); page->resize(700,500);
        auto root=page;
        if(descriptor.paneRoot!=descriptor.objectName) {
            root=new QWidget(page); root->setObjectName(descriptor.paneRoot); root->resize(700,500);
        }
        QWidget secondary; secondary.setObjectName(descriptor.auxiliaryWindow); secondary.resize(500,400);
        auto auxiliary=new QWidget(&secondary); auxiliary->setObjectName("frameEditAuxWidgetsContainer"); auxiliary->resize(500,400);
        auto slot=new QWidget(auxiliary); slot->setObjectName(name); slot->resize(400,300);
        auto native=new QVBoxLayout(slot);
        QPointer<QLabel> content=new QLabel("Native pane"); native->addWidget(content);
        main.show(); secondary.show(); LayoutTest::settle();
        require(panePageContext(slot,&main)==root,"Auxiliary pane did not resolve its stable logical page");
        SidebarFloatSession session;
        require(session.start(slot,"Fixture",panePageContext(slot,&main),false,false,false,false).isEmpty(),
            "Auxiliary pane could not float");
        auto host=session.floatingWindow(); host->setGeometry(100,100,420,320); LayoutTest::settle();
        const auto geometry=host->geometry();
        for(int round=0;round<2;++round) {
            slot->setParent(root); slot->show(); secondary.hide(); LayoutTest::settle();
            require(session.active() && host->isVisible() && content->window()==host && host->geometry()==geometry,
                "Leaving Dual Screen lost floating content, visibility or geometry");
            page->hide(); LayoutTest::settle();
            require(!host->isVisible(),"Floating auxiliary pane ignored actual page departure");
            page->show(); LayoutTest::settle();
            require(host->isVisible() && host->geometry()==geometry,"Logical page return lost its floating pane");
            secondary.show(); slot->setParent(auxiliary); slot->show(); LayoutTest::settle();
            require(host->isVisible() && panePageContext(slot,&main)==root,"Returning to Dual Screen changed page context");
        }
        slot->setParent(root); slot->show(); secondary.hide(); LayoutTest::settle();
        require(session.dock().isEmpty(),"Pane could not dock after leaving Dual Screen");
        require(content && content->parentWidget()==slot && slot->layout()==native,
            "Screen-mode changes broke reversible layout ownership");
    }
    std::puts("PASS: catalogued hosts survive screen-mode moves and dock reversibly");
    // Startup directly in Dual Screen must discover panes outside main's tree.
    QTemporaryDir directory;
    const auto previous=qgetenv("UNBOUND_SETTINGS_FILE");
    qputenv("UNBOUND_SETTINGS_FILE",directory.filePath("settings.json").toUtf8());
    {
        QWidget mediaPage;
        QWidget regions(&mediaPage), viewer(&regions), slot(&regions);
        QToolButton demand(&mediaPage);
        demand.setCheckable(true);
        int selectionChanges=0;
        bool declineZeroHeight=false;
        QObject::connect(&demand,&QToolButton::toggled,&regions,[&] { ++selectionChanges; });
        auto arrange=[&] {
            if(declineZeroHeight && regions.height()<=0 && demand.isChecked()) {
                demand.setChecked(false);
                return;
            }
            const int right=demand.isChecked()?170:0;
            viewer.setGeometry(0,0,regions.width()-right,200);
            slot.setGeometry(viewer.width(),0,right,200);
            slot.setVisible(demand.isChecked());
        };
        QObject::connect(&demand,&QToolButton::toggled,&regions,arrange);
        regions.resize(640,200); mediaPage.show(); demand.setChecked(true); arrange();
        {
            MediaMetadataSpace allocation(&slot,&mediaPage,&demand);
            allocation.setExpanded(false);
            require(demand.isChecked() && slot.isHidden() && viewer.width()==640,
                "Live Media Metadata retained its native sidebar allocation");
            demand.setChecked(false); // Another native toolbar action closes the sidebar during recall.
            LayoutTest::settle();
            require(demand.isChecked() && slot.isHidden() && viewer.width()==640,
                "Restoring native Metadata delivery after an external close reinstated the sidebar");
            const int changes=selectionChanges;
            arrange(); LayoutTest::settle();
            require(slot.isHidden() && viewer.width()==640 && selectionChanges==changes,
                "A repeated native allocation unnecessarily toggled Metadata");
            regions.resize(800,200); arrange(); LayoutTest::settle();
            require(demand.isChecked() && slot.isHidden() && viewer.width()==800,
                "Native resize reintroduced the empty Metadata column");
            // Compacting Media to zero height must preserve Metadata delivery without toggling off/on.
            const int beforeCompact=selectionChanges;
            declineZeroHeight=true;
            regions.resize(800,0); LayoutTest::settle();
            require(demand.isChecked() && slot.isHidden() && selectionChanges==beforeCompact,
                "Compacting Media to zero height toggled or lost Metadata delivery");
            regions.resize(800,200); arrange(); LayoutTest::settle();
            require(demand.isChecked() && slot.isHidden() && viewer.width()==800 && selectionChanges==beforeCompact,
                "Expanding Media from zero height toggled Metadata or failed to reclaim its column");
            declineZeroHeight=false;
            const int beforeDrag=selectionChanges;
            MainWindowResizeEvent::notify(&mediaPage,true);
            for(int width:{840,900,800}) {
                regions.resize(width,200);
                arrange();
                require(slot.isHidden() && viewer.width()==width, "Native resize exposed the Metadata placeholder");
                LayoutTest::settle();
                require(selectionChanges==beforeDrag+1 && !demand.isChecked(), "Metadata was remeasured during a resize gesture");
            }
            MainWindowResizeEvent::notify(&mediaPage,false);
            LayoutTest::settle();
            require(selectionChanges==beforeDrag+2 && demand.isChecked() && slot.isHidden() && viewer.width()==800,
                "Ending the resize failed to restore Metadata delivery once at the final allocation");
            mediaPage.hide(); LayoutTest::settle();
            require(!demand.isChecked(),"Media kept requesting Metadata on another page");
            mediaPage.show(); LayoutTest::settle();
            require(demand.isChecked() && slot.isHidden() && viewer.width()==800,
                "Media page return lost Metadata delivery or its reclaimed space");
            demand.click(); LayoutTest::settle();
            require(slot.isVisible() && viewer.width()==630 && NativeToggleState::checked(&demand),
                "Explicit reveal did not restore native Metadata allocation");
        }
    }
    // Reapplying reclaimed Metadata bounds must preserve active MediaRowSpace
    // vertical expansion without a one-turn bounce back to native row height.
    {
        QWidget mediaPage;
        QWidget regions(&mediaPage), viewer(&regions), pool(&regions), divider(&regions), slot(&regions);
        divider.setObjectName("row_Splitter");
        QToolButton demand(&mediaPage);
        demand.setCheckable(true);
        auto arrange=[&] {
            const int right=demand.isChecked()?170:0;
            const int width=regions.width()-right;
            viewer.setGeometry(0,0,width,400);
            pool.setGeometry(0,401,width,199);
            divider.setGeometry(0,398,width,6);
            slot.setGeometry(width,0,right,600);
            slot.setVisible(demand.isChecked());
        };
        QObject::connect(&demand,&QToolButton::toggled,&regions,arrange);
        regions.resize(800,600); mediaPage.show(); demand.setChecked(true); arrange();
        MediaRowSpace rows(&regions);
        MediaMetadataSpace allocation(&slot,&mediaPage,&demand);
        allocation.setExpanded(false);
        rows.reconcile([&](QWidget *w){ return w==&pool; });
        require(viewer.geometry()==QRect(0,0,800,600) && !regions.rect().intersects(pool.geometry()) && slot.isHidden(),
            "MediaRowSpace and MediaMetadataSpace did not combine cleanly");
        // Resolve reasserts the open layout; MediaMetadataSpace must restore the
        // row-expanded height directly without waiting for another MediaRowSpace turn.
        arrange();
        LayoutTest::settle();
        require(viewer.geometry()==QRect(0,0,800,600) && !regions.rect().intersects(pool.geometry()) && slot.isHidden(),
            "MediaMetadataSpace bounced viewer height back to its un-expanded row allocation");
        // Revealing Metadata keeps the row-expanded height while returning the sidebar width.
        allocation.setExpanded(true);
        require(viewer.geometry()==QRect(0,0,630,600) && slot.isVisible(),
            "Revealing Metadata dropped the active MediaRowSpace height");
    }
    // Reentrant teardown during MediaMetadataSpace::measure()'s native click must not UAF or leave updates disabled.
    {
        QWidget mediaPage;
        QWidget regions(&mediaPage), viewer(&regions), slot(&regions);
        QToolButton demand(&mediaPage);
        demand.setCheckable(true);
        regions.resize(640,200); mediaPage.show(); demand.setChecked(true);
        std::unique_ptr<MediaMetadataSpace> allocation(new MediaMetadataSpace(&slot,&mediaPage,&demand));
        QObject::connect(&demand,&QToolButton::toggled,&regions,[&](bool on) {
            if(on) allocation.reset();
        });
        allocation->setExpanded(false);
        require(!allocation && regions.updatesEnabled(),
            "Reentrant MediaMetadataSpace teardown during measure() left updates disabled");
    }
    const QString metadataKey="Media/frameMediaPageMetadataWidget";
    PaneSettings seed;
    require(seed.saveFloating("Media/frameMediaPageVideoPlayers",true).isEmpty()
        && seed.saveFloating("Media/frameMediaPageAudioWidgets",true).isEmpty()
        && seed.saveToggle("Media/frameMediaPageAudioWidgets",false).isEmpty(),"Could not seed floating Media players");
    require(seed.saveToggle("Media/frameMediaPageMediaStorage",false).isEmpty()
        && seed.saveToggle("Media/frameMediaPageCloneTool",true).isEmpty(),"Could not seed independent Storage visibility");
    require(seed.saveFloating(metadataKey,true).isEmpty() && seed.saveToggle(metadataKey,false).isEmpty(),
        "Could not seed a floating Metadata panel with its docked sidebar collapsed");
    QWidget main; main.setObjectName("UiMainWindow"); main.resize(700,500);
    auto page=new QWidget(&main); page->setObjectName("WStackPage_Conform"); page->resize(700,500);
    auto root=new QWidget(page); root->setObjectName("frameEditPageWidgetsContainer"); root->resize(700,500);
    QWidget secondary; secondary.setObjectName("UiEditPanelAux"); secondary.resize(500,400);
    auto column=new QVBoxLayout(&secondary);
    auto slot=new QWidget; slot->setObjectName("frameEditPageMediaPool"); column->addWidget(slot);
    auto content=new QVBoxLayout(slot); content->addWidget(new QLabel("Media Pool"));
    main.show(); secondary.show(); LayoutTest::settle();
    require(startController(),"Auxiliary startup controller failed"); LayoutTest::settle();
    require(slot->findChild<QToolButton *>("resolvePaneUndockButton"),"Startup discovery missed auxiliary Media Pool");
    // Media's Dual Screen toolbar can be in main while its pane lives on the peer.
    page->hide(); secondary.hide();
    auto media=new QWidget(&main); media->setObjectName("WStackPage_Browse");
    auto selector=new QToolButton(media);
    selector->setObjectName("btnMediaToggleInspectorPanelVisibilityDSM");
    selector->setCheckable(true); selector->setChecked(true);
    QWidget mediaPeer; mediaPeer.setObjectName("UiMediaPanelAux");
    auto inspector=new QWidget(&mediaPeer); inspector->setObjectName("frameMediaPageInspector");
    (new QVBoxLayout(&mediaPeer))->addWidget(inspector);
    mediaPeer.resize(500,400);
    auto title=new QWidget; title->setObjectName("frameEffectsWidgetsTitle");
    (new QVBoxLayout(inspector))->addWidget(title);
    auto options=new QToolButton; options->setObjectName("btnTitleOptions");
    (new QHBoxLayout(title))->addWidget(options);
    QObject::connect(selector,&QToolButton::clicked,inspector,&QWidget::setVisible);
    media->show(); mediaPeer.show(); LayoutTest::settle();
    auto button=title->findChild<QToolButton *>("resolvePaneUndockButton");
    require(button,"Media Inspector did not acquire its native header button");
    button->click(); LayoutTest::settle();
    require(!selector->isChecked() && inspector->isHidden() && title->isVisible()
        && title->window()->objectName()=="unboundFloating_frameMediaPageInspector",
        "Floating auxiliary Media Inspector lost its content or missed its primary toolbar");
    button->click(); LayoutTest::settle();
    require(selector->isChecked() && inspector->isVisible() && title->parentWidget()==inspector,
        "Docking auxiliary Media Inspector did not restore native content and visibility");
    auto metadata=new QWidget;
    metadata->setObjectName("frameMediaPageMetadataWidget"); mediaPeer.layout()->addWidget(metadata);
    auto metadataSelector=new QToolButton(media);
    metadataSelector->setObjectName("btnMediaToggleMetadataPanelVisibilityDSM"); metadataSelector->setCheckable(true);
    QObject::connect(metadataSelector,&QToolButton::toggled,metadata,&QWidget::setVisible);
    auto header=new QWidget;
    header->setObjectName("frameMetadataTop"); (new QVBoxLayout(metadata))->addWidget(header);
    auto presets=new QToolButton;
    presets->setObjectName("btnPresetsSelector"); (new QHBoxLayout(header))->addWidget(presets);
    metadata->hide(); metadataSelector->show(); LayoutTest::settle();
    auto metadataButton=header->findChild<QToolButton *>("resolvePaneUndockButton");
    require(metadataButton && metadataSelector->isChecked() && !NativeToggleState::checked(metadataSelector) && metadata->isHidden() && header->isVisible()
        && header->window()->objectName()=="unboundFloating_frameMediaPageMetadataWidget",
        "Restored Media Metadata did not release its native slot");
    // Resolve only publishes new Media selections while a native Metadata selector is on.
    auto clipSelection=new QToolButton(media);
    QObject::connect(clipSelection,&QToolButton::clicked,header,[=] {
        if(metadataSelector->isChecked()) header->setWindowTitle("Clip B");
    });
    clipSelection->click();
    require(header->windowTitle()=="Clip B" && metadata->isHidden(), "Reclaiming the sidebar stopped native clip delivery");
    metadataButton->click(); LayoutTest::settle();
    require(header->parentWidget()==metadata && metadataSelector->isChecked(),"Media Metadata failed to redock");
    metadataButton->click(); LayoutTest::settle();
    require(metadataSelector->isChecked() && !NativeToggleState::checked(metadataSelector) && metadata->isHidden() && header->isVisible()
        && header->window()->objectName()=="unboundFloating_frameMediaPageMetadataWidget",
        "Manual Media Metadata detachment left the native sidebar open");
    std::puts("PASS: Media Metadata reclaims its sidebar on startup and manual detachment, and restores it on docking");
    testMediaPlayers(media);
    testMediaClone(media);
    delete qApp->findChild<QObject *>("UnboundPaneController");
    if(previous.isNull())qunsetenv("UNBOUND_SETTINGS_FILE");else qputenv("UNBOUND_SETTINGS_FILE",previous);
    std::puts("PASS: controller startup discovers catalogued auxiliary panes outside the main window");
}
