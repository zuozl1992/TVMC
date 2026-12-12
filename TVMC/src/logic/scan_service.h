#pragma once

#include "multimedia/stream_info.h"
#include <QObject>
#include <QQueue>
#include <QSet>
#include <QStringList>

namespace Iptv::Multimedia {
class ScannerStreamProbe;
}

namespace Iptv::Logic {

/**
 * @brief 扫描服务
 *        在所属线程中调度探测器，所有计数及IP去重状态仅由该线程访问。
 */
class ScanService : public QObject
{
    Q_OBJECT

public:
    explicit ScanService(QObject *parent = nullptr);
    ~ScanService() override;

    void setUrlList(const QStringList &urls);
    void setThreadMax(int max);
    void setTimeout(int ms);
    void setAutoStep(bool enabled);
    void setSlowScan(bool enabled);

    void start();
    /** @brief 异步取消，所有探测线程退出后发出scanStopped */
    void stop();
    bool isRunning() const;

signals:
    void scanProgress(int pos, int total, int okCount, int errorCount);
    void scanResult(const Multimedia::StreamInfo &info);
    void currentUrlChanged(const QString &url);
    void currentStageChanged(const QString &url, const QString &stage);
    void scanFinished();
    void scanStopped();

protected:
    /** @brief 创建独立探测器，便于替换探测实现及离线测试 */
    virtual Multimedia::ScannerStreamProbe *createProbe(const QString &url);

private:
    void scheduleNext();
    void finishScan();

    QStringList m_urlList;
    int m_threadMax = 8;
    int m_timeout = 500;
    bool m_autoStep = false;
    bool m_slowScan = false;

    QQueue<QString> m_pendingUrls;
    int m_pos = 0;
    int m_okCount = 0;
    int m_errorCount = 0;
    bool m_running = false;
    bool m_stopping = false;
    QSet<QString> m_successfulIps;
    QSet<Multimedia::ScannerStreamProbe *> m_probes;
};

} // namespace Iptv::Logic
