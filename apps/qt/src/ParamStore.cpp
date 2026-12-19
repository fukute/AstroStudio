#include "ParamStore.h"

#include "FileAccess.h"

#include "CoreBridge.h"

void ParamStore::setComponentId(const QString& id) {
    if (id == id_) return;
    id_ = id;
    params_.clear();
    resetParams(0);
    emit componentChanged();
}

QString ParamStore::value(int, const QString& key) const { return params_.value(key); }

void ParamStore::setValue(int, const QString& key, const QString& v) {
    if (params_.value(key) == v && params_.contains(key)) return;
    params_.insert(key, v);
    ++revision_;
    emit revisionChanged();
}

void ParamStore::resetParams(int) {
    for (const QVariant& p : Catalog::instance().component(id_).value("params").toList())
        params_.insert(p.toMap().value("key").toString(), p.toMap().value("defaultValue").toString());
    ++revision_;
    emit revisionChanged();
}

QStringList ParamStore::files(int, const QString& key) const {
    return params_.value(key).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

void ParamStore::addFiles(int, const QString& key, const QVariantList& urls) {
    // (documents of other apps on phones are copied first, in the background)
    FileAccess::instance().importImages(urls, this, [this, key](const QStringList& paths) {
        QStringList list = files(0, key);
        for (const QString& p : paths)
            if (!list.contains(p)) list << p;
        setValue(0, key, list.join(QLatin1Char('\n')));
    });
}

void ParamStore::removeFiles(int, const QString& key, const QStringList& paths) {
    QStringList list = files(0, key);
    for (const QString& p : paths) list.removeAll(p);
    setValue(0, key, list.join(QLatin1Char('\n')));
}

void ParamStore::clearFiles(int, const QString& key) { setValue(0, key, QString()); }

QVariantMap ParamStore::params() const {
    QVariantMap m;
    for (auto it = params_.constBegin(); it != params_.constEnd(); ++it) m.insert(it.key(), it.value());
    return m;
}
