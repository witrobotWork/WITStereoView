#include "imuattitudeview.h"
#include <QApplication>
#include <QJsonArray>
#include <QImage>
#include <cmath>
#include <iostream>
#include <stdexcept>
namespace {
int checks=0;
void check(bool v,const char *s) {++checks;if(!v)throw std::runtime_error(s);}
void near(double a,double b) {check(std::abs(a-b)<1e-8,"quaternion rotation/euler convention");}
QJsonObject sample(QJsonArray q) {return {{"valid",true},{"initialized",true},{"q_wxyz",q},{"epoch",0},{"serial_connection_id",1},{"seq",7},{"mcu_timestamp_us","1000000"}};}
}
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    try {
        std::array<double,4> q{};const double h=std::sqrt(.5);
        for(int axis=0;axis<3;++axis) {
            QJsonArray a{h,0,0,0};a[axis+1]=h;check(ImuAttitudeView::decode(sample(a),q),"unit quaternion accepted");
            auto angles=ImuAttitudeView::euler(q);near(angles[axis],90);
            const std::array<double,3> v=axis==0?std::array<double,3>{0,1,0}:std::array<double,3>{1,0,0};
            const auto r=ImuAttitudeView::rotate(q,v);
            if(axis==0) {near(r[0],0);near(r[1],0);near(r[2],1);}
            if(axis==1) {near(r[0],0);near(r[1],0);near(r[2],-1);}
            if(axis==2) {near(r[0],0);near(r[1],1);near(r[2],0);}
            auto negative=q;for(auto &n:negative)n=-n;const auto equivalent=ImuAttitudeView::rotate(negative,v);
            for(int i=0;i<3;++i)near(equivalent[i],r[i]);
        }
        auto bad=sample({2,0,0,0});check(!ImuAttitudeView::decode(bad,q),"abnormal quaternion not normalized into valid data");
        check(!ImuAttitudeView::decode(sample({1,QJsonValue::Null,0,0}),q),"NaN/null evidence rejected");
        bad=sample({1,0,0,0});bad["initialized"]=false;check(!ImuAttitudeView::decode(bad,q),"uninitialized blocked");
        bad=sample({1,0,0,0});bad["valid"]=false;check(!ImuAttitudeView::decode(bad,q),"invalid flag blocked");
        ImuAttitudeView view;view.resize(640,420);view.show();
        view.setAttitude(sample({1,0,0,0}),"file replay",true);app.processEvents();
        const auto original=view.grab().toImage();
        const auto rotated=sample({h,0,0,h});view.setAttitude(rotated,"file replay",true);app.processEvents();
        check(original.copy(80,70,480,280)!=view.grab().toImage().copy(80,70,480,280),"model pixels change with received orientation");
        near(view.report()["euler_roll_pitch_yaw_deg"].toArray()[2].toDouble(),90);
        view.resetView();near(view.report()["euler_roll_pitch_yaw_deg"].toArray()[2].toDouble(),90);
        view.setAttitude(bad,"live",true);
        check(!view.report()["valid"].toBool()&&view.report()["has_pose"].toBool(),"invalid data retains dimmed last valid orientation");
        near(view.report()["display_quaternion_wxyz"].toArray()[3].toDouble(),h);
        view.setAttitude(rotated,"live",false);check(!view.report()["valid"].toBool()&&!view.report().contains("euler_roll_pitch_yaw_deg"),"stale data never shown as live valid");
        bad["epoch"]=1;view.setAttitude(bad,"live",true);check(!view.report()["has_pose"].toBool(),"new epoch removes previous orientation");
        view.setAttitude(rotated,"replay",true);bad["epoch"]=0;bad["serial_connection_id"]=2;view.setAttitude(bad,"live",true);
        check(!view.report()["has_pose"].toBool(),"new serial scope cannot show previous orientation");
        view.clear();check(!view.report()["valid"].toBool()&&!view.report()["has_pose"].toBool(),"clear removes old pose");
        std::cout<<"PASS "<<checks<<" IMU attitude assertions\n";return 0;
    } catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
}
