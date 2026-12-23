#pragma once
// Typed state topics. Single-threaded: publish only from the UI task (services hand
// their state to it through a queue first).
#include <cstdint>

enum class Topic : uint8_t { PcStats, Media, MediaArt, Apps, AppIcon, Printer, Link, Wifi, Env, PcCtl, Count };

using Subscriber = void (*)(Topic, const void* payload, void* ctx);

constexpr int kBusMaxSubscribers = 8;

// Past kBusMaxSubscribers per topic the subscription is dropped silently.
void bus_subscribe(Topic topic, Subscriber fn, void* ctx);
void bus_publish(Topic topic, const void* payload);
void bus_reset();  // drops every subscription (tests, re-init)
