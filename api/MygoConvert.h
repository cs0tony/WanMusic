// SPDX-License-Identifier: Apache-2.0
//
// 将音源应答转换为 OnlineListModel 角色，映射应用动作、插件导出方法与错误文案。

#ifndef MYGOCONVERT_H
#define MYGOCONVERT_H

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

namespace MygoConvert {

// 一次源请求的映射结果：kind 记录 search 的类别，供回包选键。
struct SourceCall
{
    QString method;
    QVariantMap args;
    QString kind;
};

// 将应用动作映射到音源方法。无法映射时返回 false，调用方可通过 supports() 判断。
// 搜索使用 kind、offset，评论和喜欢列表把页码换算为从 0 起的偏移。
bool mapAction(const QString &action, const QVariantMap &args, SourceCall *out);

// 导出的方法由握手结果决定，首次请求可在握手完成前进入宿主队列。
bool supportsAction(const QVariantMap &sourceInfo, const QString &action);

// 错误码 → 用户文案（带源名前缀）；未识别码走通用失败。
QString errorText(const QString &code, const QString &sourceName);

// ---- 音源应答转换为 OnlineListModel 条目 ----
QVariantMap song(const QVariantMap &track);
QVariantList songs(const QVariantList &tracks);
QVariantMap playlist(const QVariantMap &item);
QVariantList playlists(const QVariantList &items);
QVariantMap album(const QVariantMap &item);
QVariantList albums(const QVariantList &items);
QVariantMap artist(const QVariantMap &item);
QVariantList artists(const QVariantList &items);
QVariantMap show(const QVariantMap &item);
QVariantList shows(const QVariantList &items);
QVariantMap station(const QVariantMap &item);
QVariantList stations(const QVariantList &items);
QVariantMap comment(const QVariantMap &item);
QVariantList comments(const QVariantList &items);

// search 回包 {[kind]:[...], more} → 按 kind 转换 + hasMore。
QVariantMap searchResult(const QVariant &value, const QString &kind);

// 动作回包统一整形为 {info, hasMore?}（LyricInfo 用 info/translate），
// 交给 ApiResultRouter 填模型。
QVariantMap actionReply(const QString &action, const QVariant &value, const QVariantMap &args);

// 宽松取列表：value 本身是列表则直用；是映射则按 keys 顺序取第一个列表值。
QVariantList pickList(const QVariant &value, const QStringList &keys);
// 分页标志取自应答中的 "more" 字段。
bool pickMore(const QVariant &value);

} // namespace MygoConvert

#endif // MYGOCONVERT_H
