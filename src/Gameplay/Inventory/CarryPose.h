#pragma once
#include <string>

// Runtime only. The legs continue playing the current locomotion clip.
struct CarryPose { std::string clip; std::string raisedClip = "Kevin_Aim_Rifle"; bool raised = false; };
struct HeldPropVisual {};
