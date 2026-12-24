#ifndef __WEBINTERFACE_H
#define __WEBINTERFACE_H

#include <FS.h>
#include <SPI.h>
#include <webFiles.h>

String humanReadableSize(uint64_t bytes);
String listFiles(const String &folder);
String readLineFromFile(File myFile);

void configureWebServer();
void startWebUi(const String &ssid, int encryptation, bool mode_ap = false);
void stopWebServerAndWifi();
extern volatile bool webUiRunning;
extern volatile bool webUiStopRequested;
extern volatile bool webPowerOffRequested;
extern volatile int webControlCommand;
extern bool shouldReboot;
extern bool updateFromSd_var;

void showWebUiInfo(bool waitForever = true);
void webUIMyNet();
void loopOptionsWebUi();

#endif //__WEBINTERFACE_H
