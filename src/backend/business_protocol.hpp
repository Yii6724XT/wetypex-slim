#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct BusinessIdentity {
  std::string model;
  std::string unique_id;
  std::string device_code;
  unsigned long long uin = 0;
};

struct BusinessTaskResult {
  int initCallbackCount = 0;
  int initError = -1;
  bool initHasUin = false;
  unsigned long long initUin = 0;
  int pairingTask = -1;
  int taskCallbackCount = 0;
  int taskError = -1;
  std::vector<unsigned char> taskResponse;
};

BusinessIdentity load_business_identity(const char *path);
bool save_business_identity(const char *path, const BusinessIdentity &identity);
void ensure_identity_fields(BusinessIdentity &identity);
uint32_t detect_operation_subcommand();
std::vector<unsigned char> build_business_request(
    uint32_t subcommand, const BusinessIdentity &identity,
    unsigned long long uin);
void parse_and_emit_business_report(uint32_t subcommand,
                                    const BusinessTaskResult &result,
                                    const BusinessIdentity &identity);
