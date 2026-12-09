#include "scan_service.h"
#include "multimedia/scanner_stream_probe.h"
#include "multimedia/ffmpeg_utils.h"
#include "url_builder.h"

#include <QTimer>

namespace Iptv::Logic {

ScanService::ScanService(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<Multimedia::StreamInfo>();
}

ScanService::~ScanService()
{
    //先取消全部探测，再等待退出；线程结束前不释放其拥有的数据。
    for (auto *probe : m_probes) {
        disconnect(probe, nullptr, this, nullptr);
        probe->cancel();
    }
    for (auto *probe : m_probes) {
        probe->wait();
        delete probe;
    }
}

void ScanService::setUrlList(const QStringList &urls)
{
    if (!m_running) m_urlList = urls;
}

void ScanService::setThreadMax(int max)
{
    if (!m_running) m_threadMax = qBound(1, max, 128);
}

void ScanService::setTimeout(int ms)
{
    if (!m_running) m_timeout = qBound(1, ms, 10000);
}

void ScanService::setAutoStep(bool enabled)
{
    if (!m_running) m_autoStep = enabled;
}

void ScanService::setSlowScan(bool enabled)
{
    if (!m_running) m_slowScan = enabled;
}

void ScanService::start()
{
    if (m_running || m_urlList.isEmpty())
        return;

    m_pendingUrls.clear();
    m_pendingUrls.append(m_urlList);
    m_pos = 0;
    m_okCount = 0;
    m_errorCount = 0;
    m_stopping = false;
    m_running = true;
    m_successfulIps.clear();
    m_busyProxyEndpoints.clear();
    QTimer::singleShot(0, this, &ScanService::scheduleNext);
}

void ScanService::stop()
{
    if (!m_running || m_stopping)
        return;

    m_stopping = true;
    for (auto *probe : m_probes)
        probe->cancel();

    if (m_probes.isEmpty())
        finishScan();
}

bool ScanService::isRunning() const
{
    return m_running;
}

Multimedia::ScannerStreamProbe *ScanService::createProbe(const QString &url)
{
    auto *probe = new Multimedia::ScannerStreamProbe(this);
    probe->setUrl(url);
    return probe;
}

void ScanService::scheduleNext()
{
    if (!m_running || m_stopping)
        return;

    //限制单次调度的工作量，大批量跳过IP时仍允许处理停止及界面事件。
    int budget = qMin(128, static_cast<int>(m_pendingUrls.size()));
    while (m_running && !m_stopping && !m_pendingUrls.isEmpty()
           && m_probes.size() < m_threadMax && budget-- > 0) {
        const QString url = m_pendingUrls.dequeue();
        if (m_autoStep && m_successfulIps.contains(UrlBuilder::getIpFromUrl(url))) {
            ++m_pos;
            //沿用原界面统计方式，将跳过项计入未成功项。
            ++m_errorCount;
            emit scanProgress(m_pos, m_urlList.size(), m_okCount, m_errorCount);
            continue;
        }

        //同一HTTP组播代理最多保留一个探测连接，避免启动多个4K组播导致503。
        //其他代理和直连组播仍可使用全局并发名额。
        const QString endpoint = Multimedia::FfmpegUtils::httpMulticastEndpoint(url);
        if (!endpoint.isEmpty() && m_busyProxyEndpoints.contains(endpoint)) {
            m_pendingUrls.enqueue(url);
            continue;
        }

        auto *probe = createProbe(url);
        probe->setTimeout(m_timeout);
        probe->setSlowScan(m_slowScan);
        m_probes.insert(probe);
        if (!endpoint.isEmpty())
            m_busyProxyEndpoints.insert(endpoint);

        connect(probe, &Multimedia::ScannerStreamProbe::probeSucceeded,
                this, [this](const Multimedia::StreamInfo &info) {
            if (m_stopping) return;
            m_successfulIps.insert(UrlBuilder::getIpFromUrl(info.url));
            ++m_pos;
            ++m_okCount;
            emit scanResult(info);
            emit scanProgress(m_pos, m_urlList.size(), m_okCount, m_errorCount);
        });
        connect(probe, &Multimedia::ScannerStreamProbe::probeFailed,
                this, [this](const QString &) {
            if (m_stopping) return;
            ++m_pos;
            ++m_errorCount;
            emit scanProgress(m_pos, m_urlList.size(), m_okCount, m_errorCount);
        });
        //结果信号先于finished排队；只有线程退出后才归还并发名额及释放对象。
        connect(probe, &QThread::finished, this, [this, probe, endpoint]() {
            m_probes.remove(probe);
            if (!endpoint.isEmpty())
                m_busyProxyEndpoints.remove(endpoint);
            probe->deleteLater();
            if (m_stopping) {
                if (m_probes.isEmpty()) finishScan();
            } else {
                scheduleNext();
            }
        });

        emit currentUrlChanged(url);
        //stop()可能由currentUrlChanged的同步接收方调用。
        if (m_stopping) probe->cancel();
        probe->start();
    }

    if (!m_running || m_stopping)
        return;
    if (m_pendingUrls.isEmpty() && m_probes.isEmpty()) {
        finishScan();
    } else if (!m_pendingUrls.isEmpty() && m_probes.isEmpty()) {
        //有运行中的代理时等待其finished触发调度，避免反复轮询被阻塞的队列。
        QTimer::singleShot(0, this, &ScanService::scheduleNext);
    }
}

void ScanService::finishScan()
{
    if (!m_running) return;
    m_running = false;
    if (m_stopping)
        emit scanStopped();
    else
        emit scanFinished();
}

} // namespace Iptv::Logic
