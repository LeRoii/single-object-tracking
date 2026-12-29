#pragma once

namespace road3_sequences {
constexpr const char* seq_seeds = "c324e14a4f82cc7a6cf49f825a92a3ec9b945ce0ac0767d180b307be785aaee2";
// The MOV headers include samples not delivered by the decoder. Require
// the complete decoded sequence used by the historical fixed-ROI replays.
struct Sequence {
  int number, width, height, count, period_us;
  const char* sha;
};
constexpr Sequence sequences[] = {
    {1, 1280, 720, 2877, 33333, "1b9c01cf41397ea8ae59c46d7ebb54e6b4449b47e36cc70f349285d7fc242c51"},
    {2, 1920, 1080, 2664, 33333, "4d6b96e88bce8eefde5f4ba5e1660129642cd4a961fbfbaa4f53b8453732a808"},
    {3, 1920, 1080, 2477, 33333, "7bcc7d703342604f541b6d2b97aa95d9883ea3d09190289dfa5337095fb4cc8f"},
    {4, 1920, 1080, 708, 33333, "23b94bd249e8109b4a3e61ec22c395147b0aad983bb4f7f0ae92a7bdad1bc6e6"},
    {5, 1280, 720, 478, 33333, "372aa446b266449e4737007baed8eab764fc2a6325f97a65d46e4fb83e3790ba"},
    {6, 1280, 720, 999, 33333, "a126d01a076e2c99487c182eab8486636cc970e314b09e33b2faaa83024d12ab"},
    {7, 2340, 1080, 3364, 41509, "88f46c47169f452e92c5e210be105c7dbd6fdcda1f48a16fdf2e0012b0cd6fe9"},
};
constexpr int seeds[][4] = {
    {590,440,78,86}, {976,573,38,52}, {1015,346,50,95}, {1031,328,42,62},
    {514,336,46,48}, {602,384,49,54}, {1204,425,27,50}};
}  // namespace road3_sequences
