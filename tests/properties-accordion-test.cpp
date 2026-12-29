#include "../src/properties-accordion.hpp"
#include <QApplication>
#include <QCheckBox>
#include <cstdlib>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#include <stdlib.h>
#endif

static void check(bool passed,const char *message) {
    if(!passed){std::cerr<<message<<'\n';std::exit(1);}
}
static QToolButton *header(QWidget &root,const QString &title) {
    for(auto *button:root.findChildren<QToolButton *>())
        if(button->accessibleName()==title)return button;
    return nullptr;
}
int main(int argc,char **argv) {
    #ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    #endif
    QApplication app(argc,argv);
    using namespace properties_ui;
    auto state=std::make_shared<AccordionState>();
    int stores=0,recalls=0;
    for(int rebuild=0;rebuild<2;++rebuild) {
        QWidget root;
        auto *rootForm=new QFormLayout(&root);
        auto *views=new QGroupBox("Saved Views",&root);
        auto *vf=new QFormLayout(views);
        for(int i=1;i<=3;++i) {
            auto *store=new QPushButton(QString("Store Current as View %1").arg(i),views);
            auto *recall=new QPushButton(QString("Recall View %1").arg(i),views);
            vf->addRow(nullptr,store);vf->addRow(nullptr,recall);
            QObject::connect(store,&QPushButton::clicked,&root,[&]{++stores;});
            QObject::connect(recall,&QPushButton::clicked,&root,[&]{++recalls;});
        }
        vf->addRow("Travel time",new QLabel("1.0",views));
        rootForm->addRow(views);
        auto *planes=new QGroupBox("Live OBS Scene Planes",&root);
        auto *pf=new QFormLayout(planes);
        auto *plane=new QGroupBox("Scene Plane 1",planes);
        auto *inner=new QFormLayout(plane);
        auto *enable=new QCheckBox("Enable",plane);enable->setChecked(true);
        inner->addRow(enable);pf->addRow(plane);rootForm->addRow(planes);
        // FOV changes real camera coordinates. Update already-live native
        // spin boxes without callbacks, rebuilding the form or losing focus.
        auto *camera=new QGroupBox("Camera",&root);
        auto *cameraForm=new QFormLayout(camera);
        auto *reference=new QDoubleSpinBox(camera);
        reference->setRange(0.02,60.0);reference->setDecimals(2);
        int changes=0;
        QObject::connect(reference,&QDoubleSpinBox::valueChanged,&root,[&](double){++changes;});
        cameraForm->addRow("FOV Reference Distance",reference);
        rootForm->addRow(camera);
        for(int i=1;i<=200;++i)syncNumericControl(reference,nullptr,0.02+i*0.01);
        check(changes==0&&reference->value()==2.02,"Numeric sync emits no recursive update");
        check(cameraForm->itemAt(0,QFormLayout::FieldRole)->widget()==reference,"Same native widget retained");
        reference->setValue(2.03);
        check(changes==1,"User control callback remains connected");
        auto *render=new QGroupBox("Rendering & Guides",&root);
        auto *rf=new QFormLayout(render);rf->addRow(new QLabel("Rendering mode",render));
        rootForm->addRow(render);
        decorate(&root,state);
        decorate(&root,state); // idempotent on same container
        auto *viewsHeader=header(root,"Saved Views");
        auto *planesHeader=header(root,"Live OBS Scene Planes");
        auto *planeHeader=header(root,"Scene Plane 1");
        auto *renderHeader=header(root,"Rendering & Guides");
        check(viewsHeader&&planesHeader&&planeHeader&&renderHeader,"headers exist");
        check(vf->rowCount()==4,"six view buttons paired into three rows + travel");
        check(vf->itemAt(0,QFormLayout::FieldRole)->layout()->count()==2,"first row contains original pair");
        if(rebuild==0) {
            check(viewsHeader->isChecked()&&!views->isHidden(),"saved views open by default");
            check(!planesHeader->isChecked()&&planes->isHidden(),"scene planes collapsed");
            check(!renderHeader->isChecked()&&render->isHidden(),"render collapsed");
            viewsHeader->click();check(views->isHidden(),"collapse hides real group");
            viewsHeader->click();check(!views->isHidden(),"expand restores real group");
            for(auto *button:views->findChildren<QPushButton *>()) {
                if(button->text()=="Store")button->click();
                if(button->text()=="Recall")button->click();
            }
            check(stores==3&&recalls==3,"existing callbacks preserved");
            planesHeader->click();planeHeader->click();
            check(!plane->isHidden()&&enable->isChecked(),"nested group expands without changing Enable");
            viewsHeader->click();
        } else {
            check(views->isHidden()&&!viewsHeader->isChecked(),"saved views state restored");
            check(!planes->isHidden()&&!plane->isHidden(),"nested expanded state restored");
            check(enable->isChecked(),"source setting untouched");
        }
    }
    return 0;
}
