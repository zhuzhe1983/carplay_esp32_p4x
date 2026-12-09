// SPDX-License-Identifier: GPL-3.0-or-later
// CoreS3 A/B probe: manufacturer SCSCL driver, no goal/torque-on/EEPROM writes.
#include <M5Unified.h>
#include <Preferences.h>
#include <SCSCL.h>
#include <PY32IOExpander_Class.hpp>
#include <memory>
#include "driver/usb_serial_jtag.h"

static constexpr uint8_t BODY = 0x6f;
static SCSCL servos;
static std::unique_ptr<m5::PY32IOExpander_Class> body_io;
static bool body_present, uart_ready;
static String message = "Fit Body, then tap Detect";
struct Report {
    uint32_t version;
    int raw[2], ping[2], communication_error[2], servo_fault[2];
    int battery_mv;
    bool body, vm_off;
    uint16_t registers[2][8]; // before/after supply-on: mode/out/in/PU/PD/drive/PWM1/config
};
static Report last;

static bool read_reg(uint8_t addr, uint8_t reg, uint8_t *data, size_t n)
{ return M5.In_I2C.readRegister(addr,reg,data,n,100000); }
static bool vm(bool on)
{
    uint8_t actual;
    if (!body_io) return false;
    body_io->digitalWrite(0,on);
    return read_reg(BODY,0x05,&actual,1) && !!(actual&1)==on;
}
static bool attach_body()
{
    if (!body_io) {
        i2c_master_bus_handle_t bus=nullptr;
        if (i2c_master_get_bus_handle(M5.In_I2C.getPort(),&bus)!=ESP_OK || !bus) return false;
        body_io=std::make_unique<m5::PY32IOExpander_Class>(bus);
    }
    bool ready=false;
    for (unsigned i=0;i<6 && !ready;++i) { delay(200);ready=body_io->begin(); }
    if (!ready) return false;
    // Boot safety: latch OFF first. Otherwise use the official HAL's VM setup;
    // in particular do not force a drive mode for VM (only RGB sets push-pull).
    if (!vm(false)) return false;
    body_io->setDirection(0,true);
    body_io->setPullMode(0,true);
    return true;
}
static void snapshot(unsigned phase)
{
    static const uint8_t regs[]={0x03,0x05,0x07,0x09,0x0b,0x13,0x1b,0x23};
    for (unsigned i=0;i<sizeof(regs);++i) {
        uint8_t v[2];last.registers[phase][i]=read_reg(BODY,regs[i],v,2)?(v[0]|(v[1]<<8)):0xffff;
    }
}
static void print_report()
{
    Serial.printf("CORES3_REPORT version=%lu body=%u vm_off=%u battery_mv=%d tx=6 rx=7 baud=1000000 usb_host=%u\n",
        (unsigned long)last.version,last.body,last.vm_off,last.battery_mv,usb_serial_jtag_is_connected());
    if (!last.version) { Serial.println("CORES3_REPORT no_saved_probe=1");return; }
    for (unsigned i=0;i<2;++i)
        Serial.printf("CORES3_SERVO id=%u ping=%d raw=%d communication_error=%d servo_fault=%d\n",
            i+1,last.ping[i],last.raw[i],last.communication_error[i],last.servo_fault[i]);
    for (unsigned p=0;p<2;++p)
        Serial.printf("CORES3_IOE phase=%u mode=%04x out=%04x in=%04x pu=%04x pd=%04x drive=%04x pwm1=%04x config=%04x\n",p,
            last.registers[p][0],last.registers[p][1],last.registers[p][2],last.registers[p][3],
            last.registers[p][4],last.registers[p][5],last.registers[p][6],last.registers[p][7]);
}
static void save_report()
{
    Preferences nvs;
    if (nvs.begin("scs3_probe",false)) {
        if (nvs.putBytes("last",&last,sizeof(last)) != sizeof(last)) Serial.println("CORES3_SAVE failed");
        nvs.end();
    }
}
static void read_timing_probe()
{
    // Pointer-only transfers and black LED refresh only. Never changes VM.
    i2c_master_bus_handle_t bus=nullptr;
    i2c_master_dev_handle_t dev=nullptr;
    if (i2c_master_get_bus_handle(M5.In_I2C.getPort(),&bus)!=ESP_OK) return;
    i2c_device_config_t cfg={};cfg.dev_addr_length=I2C_ADDR_BIT_LEN_7;cfg.device_address=BODY;cfg.scl_speed_hz=100000;
    if (i2c_master_bus_add_device(bus,&cfg,&dev)!=ESP_OK) return;
    auto read=[&](const char *name,uint8_t reg,bool stop,unsigned pause) {
        uint8_t data[2]={0};esp_err_t e;
        if (stop) {
            e=i2c_master_transmit(dev,&reg,1,100);
            if (pause) delay(pause);
            if (e==ESP_OK) e=i2c_master_receive(dev,data,sizeof(data),100);
        } else e=i2c_master_transmit_receive(dev,&reg,1,data,sizeof(data),100);
        Serial.printf("IOE_READ %s reg=%02x value=%02x%02x error=%d\n",name,reg,data[1],data[0],e);
    };
    auto m5read=[&](const char *name,uint8_t reg) {
        uint8_t data[2]={0};
        const bool ok=M5.In_I2C.readRegister(BODY,reg,data,sizeof(data),100000);
        Serial.printf("IOE_M5_READ %s reg=%02x value=%02x%02x ok=%u\n",name,reg,data[1],data[0],ok);
    };
    for (unsigned run=0;run<4;++run) {
        read("native_seed_ledcfg",0x24,false,0);
        m5read("after_native_mode_first",0x03);
        m5read("after_native_mode_second",0x03);
        read("native_mode_after_m5",0x03,false,0);
        read("native_seed_mode",0x03,false,0);
        m5read("after_native_ledcfg_first",0x24);
        m5read("after_native_ledcfg_second",0x24);
        read("native_ledcfg_after_m5",0x24,false,0);
    }
    read("ledcfg_pwm",0x24,true,2);
    read("mode_split",0x03,true,2);
    read("mode_combined",0x03,false,0);
    for (unsigned run=0;run<3;++run) {
        uint8_t previous=0x24;i2c_master_transmit(dev,&previous,1,100);delay(40);
        read("idle_combined_first",0x03,false,0);
        read("idle_combined_second",0x03,false,0);
        i2c_master_transmit(dev,&previous,1,100);delay(40);
        read("idle_split",0x03,true,2);
    }
    if (body_io) {
        for (unsigned run=0;run<3;++run) {
            for (unsigned i=0;i<12;++i) body_io->setLedColor(i,0,0,0);
            body_io->refreshLeds();
            m5read("rgb_immediate_mode_first",0x03);
            m5read("rgb_immediate_mode_second",0x03);
            read("rgb_immediate_combined",0x03,false,0);
            delay(5);read("rgb_5ms_combined",0x03,false,0);
            for (unsigned i=0;i<12;++i) body_io->setLedColor(i,0,0,0);
            body_io->refreshLeds();
            read("rgb_immediate_split",0x03,true,2);
        }
    }
    read("vm_output_end",0x05,true,2);
    i2c_master_bus_rm_device(dev);
}
static void screen()
{
    auto &lcd = M5.Display;
    lcd.fillScreen(0x0841); lcd.setTextColor(TFT_WHITE,0x0841); lcd.setTextSize(2);
    lcd.setTextWrap(false);
    lcd.setCursor(10,8); lcd.print("StackChan / CoreS3 probe");
    lcd.setCursor(10,40); lcd.printf("Body: %s",body_present?"detected":"not attached");
    lcd.setCursor(10,64); lcd.printf("Last BAT: %d mV",last.battery_mv);
    for (unsigned i=0;i<2;++i) {
        lcd.setCursor(10,88+24*i);
        if (last.version) lcd.printf("ID%u raw %d | err %d",i+1,last.raw[i],last.communication_error[i]);
        else lcd.printf("ID%u: not tested",i+1);
    }
    lcd.setCursor(10,140); lcd.setTextSize(1); lcd.print(message);
    lcd.setCursor(10,160); lcd.setTextSize(2); lcd.setTextColor(TFT_YELLOW,0x0841);
    lcd.print(usb_serial_jtag_is_connected()?"Unplug USB before Detect":"Battery only. No motion.");
    lcd.fillRoundRect(10,192,lcd.width()-20,38,6,0x34b3);
    lcd.setTextColor(TFT_BLACK,0x34b3); lcd.setCursor(90,203); lcd.print("Detect only");
}
static bool offline_wait(unsigned ms)
{
    for (unsigned n=0;n<ms;n+=20) {
        if (usb_serial_jtag_is_connected()) return false;
        delay(20);
    }
    return !usb_serial_jtag_is_connected();
}
static void detect()
{
    if (usb_serial_jtag_is_connected()) { message="Unplug all USB cables first";screen();return; }
    body_present=attach_body();
    if (!body_present) { message="Body missing. No probe.";screen();return; }
    message="Reading with manufacturer driver...";screen();
    if (uart_ready) { servos.end();uart_ready=false; }
    last={};last.version=2;last.body=true;last.raw[0]=last.raw[1]=-1;last.ping[0]=last.ping[1]=-1;
    snapshot(0);
    // The official hal_io_expander.cpp sequence: VM ON -> 200ms -> RGB
    // configuration -> 200ms -> black refresh -> 50ms -> second black refresh.
    // No UART traffic occurs during supply startup, just as the official HAL
    // does not initialize UART until after io_expander_init has completed.
    bool ok=vm(true) && offline_wait(200);
    if (ok) {
        body_io->setDirection(13,true);body_io->setPullMode(13,true);body_io->setDriveMode(13,false);body_io->setLedCount(12);
        ok=offline_wait(200);
    }
    for (unsigned refresh=0;ok && refresh<2;++refresh) {
        for (unsigned i=0;i<12;++i) body_io->setLedColor(i,0,0,0);
        body_io->refreshLeds();
        if (!refresh) ok=offline_wait(50);
    }
    snapshot(1);
    if (ok) { uart_ready=servos.begin(UART_NUM_1,1000000,6,7);ok=uart_ready; }
    uint8_t voltage[2];
    if (read_reg(0x41,2,voltage,2)) last.battery_mv=(((unsigned)voltage[0]<<8)|voltage[1])*5/4;
    for (unsigned i=0;i<2;++i) {
        if (!ok || usb_serial_jtag_is_connected()) { last.communication_error[i]=-2;continue; }
        // Official Servo::init starts with ReadPos before releasing torque.
        // Keep that order; still never issue a goal or enable-torque command.
        for (unsigned attempt=0;attempt<3 && last.raw[i]<0;++attempt) {
            if (usb_serial_jtag_is_connected()) break;
            last.raw[i]=servos.ReadPos(i+1);
            last.communication_error[i]=servos.getLastError();
            last.servo_fault[i]=servos.getState();
            if (last.raw[i]<0) delay(20);
        }
        last.ping[i]=servos.Ping(i+1);
    }
    if (uart_ready) {
        servos.EnableTorque(1,0);servos.EnableTorque(2,0);
    }
    last.vm_off=vm(false);
    if (uart_ready) { servos.end();uart_ready=false; }
    const bool replied=last.raw[0]>=0 && last.raw[0]<=1000 && last.raw[1]>=0 && last.raw[1]<=1000;
    message=!last.vm_off?"VM off not confirmed; power down":replied?"BOTH REPLY. VM OFF. Never moves.":"NO VALID POSITION. VM OFF. Log saved.";
    save_report(); print_report(); screen();
}
void setup()
{
    auto cfg=M5.config();cfg.internal_imu=false;cfg.internal_mic=false;cfg.internal_spk=false;
    M5.begin(cfg);
    Serial.begin(115200);
    // Vendor power management supplies M-Bus peripheral domains.
    M5.Power.setExtOutput(true);
    if (M5.Display.width()<M5.Display.height()) M5.Display.setRotation((M5.Display.getRotation()+1)&3);
    M5.Display.setBrightness(120);
    body_present=attach_body(); // Never turns VM on at boot.
    // Match official ordering: defer UART until after the powered IOE sequence.
    Preferences nvs;
    if (nvs.begin("scs3_probe",false)) {
        if (nvs.getBytesLength("last")==sizeof(last)) nvs.getBytes("last",&last,sizeof(last));
        if (last.version!=2) last={};
        nvs.end();
    }
    Serial.printf("CORES3_BOOT board=%d display=%dx%d body=%u uart=%u no_startup_probe no_motion\n",
        (int)M5.getBoard(),M5.Display.width(),M5.Display.height(),body_present,uart_ready);
    print_report();screen();
}
void loop()
{
    M5.update();
    const auto touch=M5.Touch.getDetail();
    if (touch.wasReleased() && touch.y>=192 && touch.y<232) detect();
    static String line;
    while (Serial.available()) {
        const char c=Serial.read();
        if (c=='\n' || c=='\r') {
            if (line=="status" || line=="diag") print_report();
            else if (line=="ioetest") read_timing_probe();
            line="";
        }
        else if (line.length()<40) line+=c;
    }
    static bool connected=true;
    const bool now=usb_serial_jtag_is_connected();
    if (now!=connected) { connected=now;screen(); }
    delay(10);
}
