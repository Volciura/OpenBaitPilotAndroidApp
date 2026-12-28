/* Run the production SD writers and backup reader on a FAT16 image in RAM. */
#include "sd_backup.h"
#include "support/archive_ram_disk.h"

static SDLogger logger;
static BBXSink blackbox;
static SDBackup backup;

uint64_t SD_MediaSeed(void) { return UINT64_C(0x1020304050607080); }

static int seed(const char *path,const void *data,UINT length) {
    FIL file;
    if(f_open(&file,path,FA_CREATE_NEW|FA_WRITE)!=FR_OK) return 0;
    UINT n=0;
    int success=!length || (f_write(&file,data,length,&n)==FR_OK && n==length);
    return f_close(&file)==FR_OK && success;
}

int backup_fixture_init(BridgeProtocol *bridge,Autopilot *boat,const void *torn,unsigned length) {
    prepare_disk();
    SDLogger_Process(&logger,&bridge->log,0);
    if(bridge->log.status!=LOG_RECORDING) return 0;
    /* Include a torn last block, an empty file, gaps, and unrelated content.
       Raw backup must preserve the evidence even when a decoder cannot parse it. */
    if(!seed("0:/OBP/0000000A.BBX",torn,length) ||
       !seed("0:/OBP/0000000F.BBX",NULL,0) ||
       !seed("0:/OBP/NOTES.TXT","private notes",13) ||
       !seed("0:/00000010.BBX","outside OBP",11)) return 0;
    for(unsigned i=0;i<32;i++) BBX_Process(&blackbox,bridge->log.media_id,0);
    if(blackbox.error || blackbox.max_id!=15) return 0;

    /* Leave OBR1 telemetry open. Listing should seal it before downloading. */
    GPS_Data gps={.valid=1,.fix_quality=1,.hdop=.85f,.satellites=10};
    OrientationData imu={0};
    Power_Data power={.valid=1,.voltage_v=11.75f,.current_a=3};
    boat->trace.sequence=1;
    boat->trace.count=boat->trace.next=1;
    boat->trace.records[0]=(AP_TraceRecord){.sequence=1,.latitude_e7=501234567,
        .longitude_e7=-379876543,.motor_us=1580,.gps_ok=1};
    SDLogger_Capture(&logger,&bridge->log,boat,&gps,&imu,&power,0);
    SDLogger_Process(&logger,&bridge->log,0);
    return logger.archive.active && bridge->log.written==1;
}

void backup_fixture_process(BridgeProtocol *bridge,uint32_t now) {
    /* Multiple outer loop passes per network frame as on a real controller.
       Use the bridge clock for the worker's request timeout. */
    for(unsigned i=0;i<32;i++) {
        SDLogger_Process(&logger,&bridge->log,now);
        BBX_Process(&blackbox,bridge->log.media_id,now);
        SDBackup_Process(&backup,&logger,&bridge->log,&blackbox,&bridge->backup,now);
    }
}

int backup_fixture_read(const char *path,void *output,unsigned capacity) {
    FIL file;
    if(f_open(&file,path,FA_READ)!=FR_OK) return -1;
    UINT n=0;
    int ok=f_size(&file)<=capacity && f_read(&file,output,capacity,&n)==FR_OK;
    return f_close(&file)==FR_OK && ok?(int)n:-1;
}
