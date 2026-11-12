#include "app-logging.h"
#include "externallauncher.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QProcess>

#ifdef Q_OS_WIN
#include <objbase.h>
#include <shellapi.h>
#include <windows.h>
#include <string>
#endif

namespace {

quint16 readUInt16(const QByteArray &data, int offset)
{
    return quint16(quint8(data.at(offset)))
        | (quint16(quint8(data.at(offset + 1))) << 8);
}

quint32 readUInt32(const QByteArray &data, int offset)
{
    return quint32(quint8(data.at(offset)))
        | (quint32(quint8(data.at(offset + 1))) << 8)
        | (quint32(quint8(data.at(offset + 2))) << 16)
        | (quint32(quint8(data.at(offset + 3))) << 24);
}

}  // namespace

ExternalLauncher::Kind ExternalLauncher::executableKind(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return Kind::Unknown;
    }

    const QByteArray dosHeader = file.read(64);
    if (dosHeader.size() < 64 || !dosHeader.startsWith(QByteArrayLiteral("MZ"))) {
        return Kind::Unknown;
    }

    const quint32 peOffset = readUInt32(dosHeader, 0x3C);
    // 94 = PE 签名 4 + COFF 头 20 + 到 Subsystem 为止的可选头 70。
    if (peOffset < 64 || qint64(peOffset) + 94 > file.size()) {
        return Kind::Unknown;
    }
    if (!file.seek(peOffset)) {
        return Kind::Unknown;
    }

    const QByteArray ntHeaders = file.read(94);
    if (ntHeaders.size() < 94 || !ntHeaders.startsWith(QByteArray("PE\0\0", 4))) {
        return Kind::Unknown;
    }
    if (readUInt16(ntHeaders, 4 + 16) < 70) {
        return Kind::Unknown;
    }

    switch (readUInt16(ntHeaders, 4 + 20 + 68)) {
    case 2:
        return Kind::Gui;
    case 3:
        return Kind::Console;
    default:
        return Kind::Unknown;
    }
}

QString ExternalLauncher::launch(const QString &program, const QString &workingDirectory)
{
#ifdef Q_OS_WIN
    // Shell 可能调用 COM 扩展；GUI 主线程通常已初始化，QCoreApplication 测试进程则需要这里初始化。
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"open";
    info.nShow = SW_SHOWNORMAL;

    const std::wstring nativeProgram = QDir::toNativeSeparators(program).toStdWString();
    const std::wstring nativeDirectory = QDir::toNativeSeparators(workingDirectory).toStdWString();
    info.lpFile = nativeProgram.c_str();
    info.lpDirectory = nativeDirectory.empty() ? nullptr : nativeDirectory.c_str();

    const BOOL succeeded = ShellExecuteExW(&info);
    const DWORD errorCode = succeeded ? ERROR_SUCCESS : GetLastError();
    if (comResult == S_OK || comResult == S_FALSE) {
        CoUninitialize();
    }
    if (succeeded) {
        return QString();
    }

    qCWarning(AppLogging::processes()) << "Shell 启动失败:" << program << "错误码:" << errorCode;
    return describeError(int(errorCode));
#else
    return QProcess::startDetached(program, QStringList(), workingDirectory)
        ? QString() : QStringLiteral("无法启动程序。");
#endif
}

QString ExternalLauncher::describeError(int errorCode)
{
    if (errorCode == 0) {
        return QString();
    }
#ifdef Q_OS_WIN
    switch (errorCode) {
    case ERROR_CANCELLED:
        return QStringLiteral("已取消管理员授权，程序未启动。");
    case ERROR_ELEVATION_REQUIRED:
        return QStringLiteral("该程序需要管理员权限，系统未能提升权限。");
    case ERROR_ACCESS_DENIED:
        return QStringLiteral("系统拒绝访问，可能被安全软件拦截。");
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        return QStringLiteral("找不到程序文件，可能已被移动或删除。");
    case ERROR_SHARING_VIOLATION:
        return QStringLiteral("文件正被其他程序占用，请关闭后重试。");
    case ERROR_BAD_EXE_FORMAT:
        return QStringLiteral("文件不是可执行的 Windows 程序，可能下载不完整或已损坏。");
    case ERROR_EXE_MACHINE_TYPE_MISMATCH:
        return QStringLiteral("程序架构与当前系统不匹配。");
    case ERROR_MOD_NOT_FOUND:
        return QStringLiteral("缺少程序所需的 DLL 或运行库。");
    case ERROR_NO_ASSOCIATION:
        return QStringLiteral("系统没有可打开该文件的程序。");
    case ERROR_VIRUS_INFECTED:
        return QStringLiteral("安全软件阻止了该程序运行。");
    default:
        break;
    }
#endif
    const QString detail = qt_error_string(errorCode).trimmed();
    return detail.isEmpty()
        ? QStringLiteral("系统错误 %1（无法获取详细原因）。").arg(errorCode)
        : QStringLiteral("系统错误 %1：%2").arg(errorCode).arg(detail);
}
