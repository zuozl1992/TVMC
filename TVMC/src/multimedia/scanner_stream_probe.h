#pragma once

#include "stream_info.h"
#include <QThread>
#include <QString>
#include <QElapsedTimer>
#include <atomic>

namespace Iptv::Multimedia {

/**
 * @brief Scanner流媒体探测线程
 *        使用FFmpeg在后台线程中探测视频流的分辨率、帧率等信息
 *        重命名自Scanner的StreamProbe，避免与Manager的StreamProbe冲突
 */
class ScannerStreamProbe : public QThread
{
    Q_OBJECT

public:
    explicit ScannerStreamProbe(QObject *parent = nullptr);
    ~ScannerStreamProbe() override;

    /** @brief 可从其他线程调用，在FFmpeg中断回调中终止阻塞I/O */
    void cancel();

    /** @brief 设置待探测的URL */
    void setUrl(const QString &url);

    /** @brief 设置I/O超时（毫秒）；HTTP流代理至少等待5秒，10000沿用不限时模式。 */
    void setTimeout(int ms);

    /** @brief 精细扫描对瞬态失败最多重试两次；关闭时只探测一次。 */
    void setSlowScan(bool enabled);

signals:
    /** @brief packet_detection / media_info, for the scan status display. */
    void probeStageChanged(const QString &stage);

    /** @brief 探测成功信号
     *  @param info 流媒体信息 */
    void probeSucceeded(const StreamInfo &info);

    /** @brief 探测失败信号
     *  @param error 错误信息 */
    void probeFailed(const QString &error);

protected:
    void run() override;

private:
    static int interruptCallback(void *opaque);

    std::atomic_bool m_cancelled{false};
    QElapsedTimer m_timer;
    int m_phaseTimeout = 0;
    QString m_url;              ///< 待探测的URL
    int m_timeout = 500;        ///< 单次I/O等待时间，非整个媒体信息探测的时限
    bool m_slowScan = false;    ///< 慢速扫描模式
    int m_retryCount = 2;       ///< 重试次数
};

} // namespace Iptv::Multimedia
