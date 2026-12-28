/* Firmware logger plus real FatFs, running on a test-only RAM card. */
#include "sd_logger.h"
#include "support/archive_ram_disk.h"
static SDLogger logger;
static uint32_t now;
uint64_t SD_MediaSeed(void) { return UINT64_C(0x0102030405060708); }
void fixture_init(BridgeProtocol *bridge) {
    now=0;
    prepare_disk();
    memset(&logger,0,sizeof(logger));
    SDLogger_Process(&logger,&bridge->log,now);
}
void fixture_capture(BridgeProtocol *bridge,Autopilot *a,unsigned n) {
    GPS_Data gps={.valid=1,.hdop=.8f,.satellites=10};
    OrientationData imu={0};
    Power_Data power={.valid=1,.voltage_v=11.75f,.current_a=3};
    while(n--) {
        now+=200;
        uint32_t seq=++a->trace.sequence;
        a->trace.records[0]=(AP_TraceRecord){.sequence=seq,.timestamp_ms=now,
            .latitude_e7=501234567,.longitude_e7=-379876543,.motor_us=1500+seq,.gps_ok=1};
        a->trace.count=a->trace.next=1;
        SDLogger_Capture(&logger,&bridge->log,a,&gps,&imu,&power,now);
        SDLogger_Process(&logger,&bridge->log,now);
    }
}
void fixture_process(BridgeProtocol *bridge) {
    now+=40;
    SDLogger_Process(&logger,&bridge->log,now);
}
