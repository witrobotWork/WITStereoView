#pragma once
#include <QString>
#include <QByteArray>
#include <QVector>
#include <memory>
#ifdef Q_OS_WIN
struct IBaseFilter;
#endif

struct UvcProperty {
    QString name,unit;
    long id=0, minimum=0, maximum=0, step=1, defaultValue=0, value=0;
    bool camera=false, autoSupported=false, manualSupported=false, automatic=false;
};
// Uses the same standard Windows camera interfaces as AMCap. The driver owns
// units and ranges; unsupported properties never become writable UI controls.
class UvcControls {
public:
    UvcControls();
    ~UvcControls();
    bool open(const QByteArray &qtId,const QString &name,QString *error);
#ifdef Q_OS_WIN
    bool attachCaptureFilter(IBaseFilter *filter,QString *error);
#endif
    void close();
    QVector<UvcProperty> properties() const;
    bool set(UvcProperty &property,long value,bool automatic,QString *error);
    bool showPropertyPages(quintptr parent,QString *error);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
