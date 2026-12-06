// Settings of one process kept apart from a sequence or a history (the dialogs of 複数ファイルの合成 and
// チャンネル合成): the same functions as Studio / Adjust, so ParamEditor and FileListEditor work with it.
#pragma once

#include <QHash>
#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

class ParamStore : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString componentId READ componentId WRITE setComponentId NOTIFY componentChanged)
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)

public:
    explicit ParamStore(QObject* parent = nullptr) : QObject(parent) {}

    QString componentId() const { return id_; }
    void setComponentId(const QString& id);  // the default settings of that process
    int revision() const { return revision_; }

    Q_INVOKABLE QString value(int step, const QString& key) const;
    Q_INVOKABLE void setValue(int step, const QString& key, const QString& value);
    Q_INVOKABLE void resetParams(int step);
    Q_INVOKABLE QStringList files(int step, const QString& key) const;
    Q_INVOKABLE void addFiles(int step, const QString& key, const QVariantList& urls);
    Q_INVOKABLE void removeFiles(int step, const QString& key, const QStringList& paths);
    Q_INVOKABLE void clearFiles(int step, const QString& key);
    Q_INVOKABLE QVariantMap params() const;

signals:
    void componentChanged();
    void revisionChanged();

private:
    QString id_;
    QHash<QString, QString> params_;
    int revision_ = 0;
};
