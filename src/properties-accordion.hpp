#pragma once
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>
#include <QWidget>
#include <QSizePolicy>
#include <QString>
#include <QCursor>
#include <QVariant>
#include <QDoubleSpinBox>
#include <QSignalBlocker>
#include <QMetaObject>
#include <algorithm>
#include <map>
#include <memory>

namespace properties_ui {
// Sync existing OBS controls on the GUI thread. Block notifications to
// preserve the live WidgetInfo callbacks without firing another source update.
inline void syncNumericControl(QDoubleSpinBox *spin,QWidget *doubleSlider,double value) {
    if(spin) {
        const QSignalBlocker blocker(spin);
        spin->setValue(value);
    }
    if(doubleSlider) {
        const QSignalBlocker blocker(doubleSlider);
        QMetaObject::invokeMethod(doubleSlider,"setDoubleVal",Qt::DirectConnection,Q_ARG(double,value));
    }
}
struct AccordionState {
    std::map<QString,bool> expanded;
};

// OBS connects these exact QPushButtons to its WidgetInfo callbacks. Move
// the widgets, not the callbacks: takeRow removes layout items without
// destroying their widgets. Preserve all original enabled/disabled states.
inline void pairSavedViewButtons(QGroupBox *box) {
    auto *form=qobject_cast<QFormLayout *>(box->layout());
    if(!form)return;
    for(int n=1;n<=3;++n) {
        const auto title=QStringLiteral("Shot %1").arg(n);
        QPushButton *store=nullptr,*recall=nullptr;
        for(auto *button:box->findChildren<QPushButton *>(QString(),Qt::FindDirectChildrenOnly)) {
            if(button->text()==QStringLiteral("Store Current as ")+title)store=button;
            if(button->text()==QStringLiteral("Recall ")+title)recall=button;
        }
        if(!store||!recall)continue;
        int storeRow=-1,recallRow=-1;
        QFormLayout::ItemRole storeRole,recallRole;
        form->getWidgetPosition(store,&storeRow,&storeRole);
        form->getWidgetPosition(recall,&recallRow,&recallRole);
        if(storeRow<0||recallRow<0||storeRow==recallRow)continue;
        const int row=std::min(storeRow,recallRow);
        const auto first=form->takeRow(store);
        const auto second=form->takeRow(recall);
        // Only delete the detached layout items, never the existing buttons.
        delete first.labelItem;delete first.fieldItem;
        delete second.labelItem;delete second.fieldItem;
        store->setToolTip(QStringLiteral("Store the current camera as ")+title);
        recall->setToolTip(QStringLiteral("Recall ")+title);
        store->setAccessibleName(QStringLiteral("Store ")+title);
        recall->setAccessibleName(QStringLiteral("Recall ")+title);
        store->setText(QStringLiteral("Store"));
        recall->setText(QStringLiteral("Recall"));
        store->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        recall->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        auto *buttons=new QHBoxLayout();
        buttons->setContentsMargins(0,0,0,0);
        buttons->addWidget(store,1);
        buttons->addWidget(recall,1);
        form->insertRow(row,title,buttons);
    }
}

inline bool eligibleTitle(const QString &title) {
    return title==QStringLiteral("Camera Flights")||title==QStringLiteral("Camera")||
           title==QStringLiteral("Model & File")||title==QStringLiteral("Live OBS Scene Planes")||
           title==QStringLiteral("Model Transform")||title==QStringLiteral("Lighting & Environment")||
           title==QStringLiteral("Rendering & Guides")||title.startsWith(QStringLiteral("Scene Plane "));
}

// Add an independent header and hide/show the original native QGroupBox.
// Never set QGroupBox checkability (that would change OBS source settings).
inline void installCollapsibleGroup(QGroupBox *group,const std::shared_ptr<AccordionState>& state) {
    if(!group||group->isCheckable()||group->property("3dModelAccordionInstalled").toBool())return;
    const QString title=group->title();
    if(!eligibleTitle(title)||!group->parentWidget())return;
    auto *form=qobject_cast<QFormLayout *>(group->parentWidget()->layout());
    if(!form)return;
    int row=-1;
    QFormLayout::ItemRole role;
    form->getWidgetPosition(group,&row,&role);
    if(row<0||role!=QFormLayout::SpanningRole)return;
    group->setProperty("3dModelAccordionInstalled",true);
    if(title==QStringLiteral("Camera Flights"))pairSavedViewButtons(group);
    const auto item=form->takeRow(group);
    delete item.labelItem;delete item.fieldItem;
    auto *header=new QToolButton(group->parentWidget());
    header->setObjectName(QStringLiteral("3dModelAccordionHeader"));
    auto displayTitle=title;
    header->setText(displayTitle.replace(QStringLiteral("&"),QStringLiteral("&&")));
    header->setAccessibleName(title);
    header->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    header->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
    header->setMinimumHeight(28);
    header->setCursor(Qt::PointingHandCursor);
    header->setCheckable(true);
    group->setTitle(QString());
    form->insertRow(row,header);
    form->insertRow(row+1,group);
    const auto it=state->expanded.find(title);
    const bool open=it==state->expanded.end()?title==QStringLiteral("Camera Flights"):it->second;
    header->setChecked(open);
    auto apply=[group,header,state,title](bool expanded) {
        state->expanded[title]=expanded;
        header->setArrowType(expanded?Qt::DownArrow:Qt::RightArrow);
        header->setToolTip(expanded?QStringLiteral("Collapse ")+title:QStringLiteral("Expand ")+title);
        group->setVisible(expanded);
        group->updateGeometry();
        if(group->parentWidget())group->parentWidget()->updateGeometry();
    };
    QObject::connect(header,&QToolButton::toggled,group,apply);
    apply(open);
}

inline void decorate(QWidget *container,const std::shared_ptr<AccordionState>& state) {
    if(!container)return;
    // Snapshot the original groups before adding separate headers.
    for(auto *group:container->findChildren<QGroupBox *>())
        installCollapsibleGroup(group,state);
}
} // namespace properties_ui
