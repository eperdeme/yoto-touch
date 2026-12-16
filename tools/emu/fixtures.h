#pragma once
// Deterministic Yoto API JSON fixtures and pure-C++ PNG generator for tests
// and rendered screenshots.

#include <cstdint>
#include <string>
#include <vector>

namespace fixtures {

// Generate a valid RGBA PNG using uncompressed DEFLATE blocks (decodes cleanly via pngle).
std::vector<uint8_t> makeCardPng(int w, int h,
                                 uint8_t r1, uint8_t g1, uint8_t b1,
                                 uint8_t r2, uint8_t g2, uint8_t b2,
                                 uint8_t alpha = 255);

std::string sampleLibraryJson();
std::string sampleCardDetailJson(const std::string &cardId);
std::string sampleDevicesJson();
std::string sampleDeviceConfigJson(int maxVol = 70);
std::string sampleDeviceStatusJson(int currentVol = 40, int dayMode = 1,
                                   const char *activeCard = "card-01",
                                   const char *playback = "playing");

// Install default mock HTTP routes serving all sample JSONs + procedural PNG covers.
void installDefaultHttpMocks();

}  // namespace fixtures
