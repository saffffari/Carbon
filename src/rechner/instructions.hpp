#pragma once
#include "document.hpp"
#include <string>
#include <vector>
namespace photon::rechner {
enum class StepState { NotStarted, InProgress, Complete, Blocked };
enum class StepSeverity { Normal, Caution, Stop };
struct BuildStep {
 std::string id, phase, title, action, verification;
 StepState state=StepState::NotStarted; StepSeverity severity=StepSeverity::Normal;
 std::vector<std::string> prerequisites, troubleshooting, validation_codes;
 std::vector<Id> highlight_instances; std::vector<PortRef> highlight_ports;
};
struct BuildManual { std::string title, revision, source_uri; std::vector<BuildStep> steps; };
struct StepTransition { bool success=false; std::string detail; };
StepTransition set_step_state(BuildManual&,const std::string&,StepState);
std::vector<Id> highlighted_instances(const BuildManual&,const std::string&);
std::vector<PortRef> highlighted_ports(const BuildManual&,const std::string&);
std::string render_manual_markdown(const BuildManual&);
BuildManual make_volumetric_display_teensy_manual(Id teensy,Id perfboard);
} // namespace photon::rechner
