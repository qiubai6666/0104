#include "ouga-tests.h"

QString ResourceExtractor::getResourcePath() {
  return testResourceDirectory;
}
QString ResourceExtractor::getAdbPath() {
  return getResourcePath() + "/adb.exe";
}
QString ResourceExtractor::getFastbootPath() {
  return getResourcePath() + "/fastboot.exe";
}
QString ResourceExtractor::getNeilImagePath() { return {}; }

int main(int argc, char **argv) {
  if (argc == 4 && std::strcmp(argv[2], "orange-test-reboot") == 0) {
    const QByteArray scenario(argv[3]);
    if (scenario == "normal-exit") {
      std::printf("OKAY\nFinished.\n"); std::fflush(stdout);
      return 0;
    }
    if (scenario == "failed-okay") {
      std::printf("FAILED (remote: denied)\nOKAY\n"); std::fflush(stdout);
    } else if (scenario.startsWith("okay")) {
      FILE *stream = scenario == "okay-stderr" ? stderr : stdout;
      std::fprintf(stream, "OKAY\n"); std::fflush(stream);
    }
    std::this_thread::sleep_for(std::chrono::seconds(3));
    return 0;
  }
  if (argc == 3 && std::strcmp(argv[2], "orange-test-helper") == 0) {
    // The real runner launches this test executable, never any device tool.
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    std::fprintf(stderr, "FAILED (remote: injected test result)\n");
    return 0;
  }
  if (argc == 3 && std::strcmp(argv[2], "orange-test-encoding") == 0) {
    const QByteArray utf8 = QStringLiteral("连接到系统上的设备没有发挥作用。").toUtf8();
    std::fwrite(utf8.constData(), 1, 1, stderr);
    std::fflush(stderr);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::fwrite(utf8.constData() + 1, 1, size_t(utf8.size() - 1), stderr);
    std::fprintf(stderr, " (31)\n");
    std::fflush(stderr);
    const QByteArray local = QStringLiteral("本地编码中文").toLocal8Bit();
    std::fwrite(local.constData(), 1, size_t(local.size()), stdout);
    std::fprintf(stdout, "\n");
    std::fflush(stdout);
    return 0;
  }
  if (!qEnvironmentVariable("ORANGE_TEST_ARTIFACTS").isEmpty() && argc > 1) {
    const QString command = QString::fromLocal8Bit(argv[1]);
    if (command == "l" &&
        QString::fromLocal8Bit(argv[argc - 1]).endsWith(".mock-archive")) {
      const QByteArray scenario = read(QString::fromLocal8Bit(argv[argc - 1]));
      if (scenario == "archive-progress-list-failure") {
        std::fprintf(stderr, "FAILED (injected listing error)\n");
        return 0;
      }
      // Percent-looking listing text must never become extraction progress.
      std::printf("87%% \nPath = payload.bin\nSize = 100\nAttributes = A\n\n");
      return 0;
    }
    if (command == "x" &&
        QString::fromLocal8Bit(argv[argc - 1]).endsWith(".mock-archive")) {
      QString output;
      bool progressOutput = false, ordinaryOutput = false;
      for (int i = 2; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg.startsWith("-o"))
          output = arg.mid(2);
        progressOutput |= arg == "-bsp1";
        ordinaryOutput |= arg == "-bso2";
      }
      if (output.isEmpty() || !progressOutput || !ordinaryOutput)
        return 2;
      const QByteArray scenario = read(QString::fromLocal8Bit(argv[argc - 1]));
      const auto writeChunk = [](FILE *stream, const QByteArray &bytes) {
        std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stream);
        std::fflush(stream);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      };
      if (scenario != "archive-progress-silent") {
        writeChunk(stdout, "\r  0%\b\b\b 1");
        writeChunk(stdout, "2");
        writeChunk(stdout, "% ");
        writeChunk(stdout, "\r4");
        writeChunk(stderr, "8% \n");
        writeChunk(stdout, "2%\b");
        writeChunk(stderr, "\r6");
        writeChunk(stdout, "1% \n");
        writeChunk(stderr, "4% \r");
        // Reject out-of-range, signed, decimal, filenames and embedded tokens.
        writeChunk(stdout, "101% \r1234% \r-9% \r1.5% \r41% \r42% "
                           "\r98%name\nprefix 97%\nfile96%.img\n");
        writeChunk(stdout, "filename " + QByteArray(8192, 'x') + "95% \n");
        writeChunk(stdout, "\r 80% \b\b\b\b\b 100%");
      }
      if (scenario == "archive-progress-failed-marker") {
        std::fprintf(stderr, "FAILED (injected extraction error)\n");
        return 0;
      }
      if (scenario == "archive-progress-nonzero") {
        std::fprintf(stderr, "Injected extraction error\n");
        return 9;
      }
      // Modern full Ouga packages can carry minor_version=9 without source ops.
      if (!put(output + "/payload.bin", payloadBytes(false, 9)))
        return 3;
      std::fprintf(stderr, "Everything is Ok\n");
      return 0;
    }
    if (command == "-m" && argc >= 7 &&
        QString::fromLocal8Bit(argv[2]) == "--output" &&
        QString::fromLocal8Bit(argv[argc - 1]).endsWith("payload.bin")) {
      // Assert the production invocation uses bounded CPU parallelism.
      if (std::strcmp(argv[4], "--concurrency") != 0 ||
          QString::fromLocal8Bit(argv[5]).toInt() != qBound(2, QThread::idealThreadCount(), 8))
        return 11;
      const QByteArray excluded = payloadContainer(payloadPartition("boot", 0) + payloadPartition("misc", 0));
      if (read(QString::fromLocal8Bit(argv[argc - 1])) == excluded) {
        const QString output = QString::fromLocal8Bit(argv[3]);
        return put(output + "/boot.img", QByteArray(512, 'p')) &&
               put(output + "/misc.img", QByteArray(512, output.endsWith("corrupt") ? 'x' : 'p')) ? 0 : 12;
      }
      // Only this executable's fixture format is accepted; no real tools.
      const QString source = QString::fromLocal8Bit(argv[argc - 1]);
      const QByteArray bytes = read(source);
      if (bytes == payloadContainer(payloadCounterPartition("boot", 8) +
                                    payloadCounterPartition("vendor", 2))) {
        const QString out = QDir::fromNativeSeparators(QString::fromLocal8Bit(argv[3]));
        const auto chunk = [](const char *s) {
          std::fputs(s, stdout); std::fflush(stdout);
          std::this_thread::sleep_for(std::chrono::milliseconds(60));
        };
        if (!out.endsWith("counter-silent")) {
          chunk("\x1b]0;fake boot 99%|#| 8/8 [title]\a\r");
          chunk("boot 25%|##| 2/"); chunk("8 [00:00 ops/s]\r\n");
          chunk("\x1b[35mvendor 50%|##| 1/2 [00:00 ops/s]\x1b[0m\r\n");
          chunk("unknown 100%|#| 1/1 [ignored]\r\n");
          chunk("boot 99%|#| 99/8 [ignored]\r\n");
          chunk("boot 99%|#| 8/9 [ignored]\r\n");
          chunk("boot 0%|#| 0/8 [ignored]\r\n");
          chunk("boot 50%|##| 4/8 [00:00 ops/s]\r\n");
          chunk("vendor 100%|##| 2/2 [00:00 ops/s]\r\n");
          chunk("boot 100%|##| 8/8 [00:00 ops/s]\r\n");
        }
        if (out.endsWith("counter-failed-marker")) { chunk("FAILED (injected)\n"); return 0; }
        if (out.endsWith("counter-nonzero")) return 9;
        if (!put(out + "/boot.img", QByteArray(512, out.endsWith("counter-corrupt") ? 'x' : 'p')) ||
            !put(out + "/vendor.img", QByteArray(512, 'p'))) return 8;
        return 0;
      }
      const bool sourceOperation = bytes == payloadBytes(true, 9);
      if (bytes != payloadBytes() && bytes != payloadBytes(false, 9) &&
          bytes != payloadBytes(false, 9, true) && !sourceOperation &&
          bytes != mixedPayloadBytes())
        return 5;
      bool delta = false;
      for (int i = 2; i < argc - 1; ++i)
        delta |= std::strcmp(argv[i], "--old") == 0;
      if (delta != sourceOperation)
        return 7;
      const QString output = QDir::fromNativeSeparators(
          QString::fromLocal8Bit(argv[3]));
      const bool corrupt = output.contains("/corrupt-output/");
      if (!put(output + "/boot.img", QByteArray(512, corrupt ? 'x' : 'p')))
        return 6;
      std::printf("boot 100%%|########| 1/1 [00:00 ops/s]\r\n");
      std::fflush(stdout);
      return 0;
    }
    if (command == "devices" && argc == 2) {
      std::printf(
          "List of devices "
          "attached\nTEST-"
          "ADB\tdevice\nUNAUTHORIZED\tunauthorized\nOFFLINE\toffline\n");
      return 0;
    }
    if (command == "-s" && argc == 6 && std::strcmp(argv[2], "TEST-ADB") == 0) {
      if (std::strcmp(argv[3], "shell") == 0 &&
          std::strcmp(argv[4], "getprop") == 0 &&
          std::strcmp(argv[5], "ro.boot.slot_suffix") == 0) {
        std::printf("_a\n");
        return 0;
      }
      if (std::strcmp(argv[3], "exec-out") == 0 &&
          std::strcmp(argv[4], "cat") == 0 &&
          std::strcmp(argv[5], "/dev/block/by-name/xbl_config_a") == 0) {
        const auto bytes = arb(7);
        std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
        return 0;
      }
      return 4;
    }
  }
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  OugaTests tests;
  return QTest::qExec(&tests, argc, argv);
}
