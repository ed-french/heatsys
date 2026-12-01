#include <Arduino.h>
#include <TFT_eSPI.h>
#include <SPI.h>
#include "WiFi.h"
#include <Wire.h>
#include "Button2.h"
#include "esp_adc_cal.h"
#include "bmp.h"
#include <OneWire.h>
#include <DallasTemperature.h>
#include "credentials.h"
#include <HTTPClient.h>
#include <ESPAsyncWebServer.h>
#include <ElegantOTA.h>

#include <AsyncHTTPRequest_Generic.h>



/*

Heating sensor system
=======================

Monitors water temperatures heading in and out of the boiler and the states of the valves
Also







  NOTE ON COMPILING
  ==================


  Look for the library.json file in the libdeps/async http request lib and delete all the un-needed stuff 



*/







// TFT Pins has been set in the TFT_eSPI library in the User Setup file TTGO_T_Display.h
// #define TFT_MOSI            19
// #define TFT_SCLK            18
// #define TFT_CS              5
// #define TFT_DC              16
// #define TFT_RST             23
// #define TFT_BL              4   // Display backlight control pin


#define ADC_EN              14  //ADC_EN is the ADC detection enable port
#define ADC_PIN             34
#define BUTTON_1            35
#define BUTTON_2            0

#define PIN_HEAT_BUTTON     21
#define PIN_RELAY           27

#define HEATER_ON false
#define HEATER_OFF true
#define HEAT_BUTTON_PRESSED false



#define PIN_ONE_WIRE 15

#define PIN_HW_VALVE_OPEN 12
#define PIN_RAD_VALVE_OPEN 13

#define PIN_OIL_FLOW 22

#define SERVER_SEND_INTERVAL_S 300
#define TEMP_INTERVAL_S 1

#define WIFI_AT_BOOT_TIMEOUT_S 30


// Async http lib defines...
  // Level from 0-4
#define ASYNC_HTTP_DEBUG_PORT     Serial
#define _ASYNC_HTTP_LOGLEVEL_     0

#define HTTP_REQUEST_INTERVAL     1 //60  //300

#define HEARTBEAT_INTERVAL        10

#define ASYNC_HTTP_REQUEST_GENERIC_VERSION_MIN_TARGET      "AsyncHTTPRequest_Generic v1.9.1"
#define ASYNC_HTTP_REQUEST_GENERIC_VERSION_MIN             1009001
#define DEFAULT_RX_TIMEOUT           30
#define NOT_SEND_HEADER_AFTER_CONNECTED        true


const char * labels[]={"OutHW","RetHW","OutRad","RetRad"};

TFT_eSPI tft = TFT_eSPI(135, 240); // Invoke custom library
// Button2 btn1(BUTTON_1);
// Button2 btn2(BUTTON_2);

char buff[512];
int vref = 1100;
int btnCick = false;
float temperature;
char hostname[]="heating_monitor";
bool last_send_ok_flag=false;

String serverName = "http://192.168.1.125/update_hot_water_temperature";

OneWire oneWire(PIN_ONE_WIRE);
DallasTemperature sensors(&oneWire);

AsyncWebServer server(80);

AsyncHTTPRequest request; // Used to send state to the server


const char * state_names[]={"???","sending...","sent ok","send failed"};

char json_buffer[512];

DeviceAddress sensor_addresses[]={
  {0x28, 0x91, 0x44, 0x87, 0x00, 0x54, 0x6A, 0x66},
  {0x28, 0xD1, 0xE9, 0x87, 0x00, 0x95, 0x37, 0x9A},
  {0x28, 0xC7, 0x4F, 0x87, 0x00, 0x31, 0x7E, 0xD3},
  {0x28, 0x67, 0xE3, 0x87, 0x00, 0x93, 0x70, 0xFD},};

enum send_states {
  UNKNOWN_SEND_STATE=0,
  SENT_WAITING_ACK=1,
  SEND_ACKD=2,
  SEND_FAILED=3
};


const char * heating_state_names[]={"OFF","OIL","LECCY","BOTH"};

enum heating_states {
  HEATING_OFF=0,
  JUST_OIL=1,
  JUST_LECCY=2,
  HEATING_BOTH=3
};

struct system_state_s 
{
  float temps[4];
  bool hw_valve_open;
  bool rad_valve_open;
  bool oil_flowing;
};


system_state_s system_state={{-10,-10,-10,-10},false,false,false};




float g_temperatures[7]={-101.101};



int sensor_index_from_address(DeviceAddress address)
{
  for (int i=0;i<4;i++)
  {
    if (memcmp(address,sensor_addresses[i],8)==0) return i; //memcmp
  }
  return -1;
}

void system_state_as_json(char * buffer,system_state_s state)
{
  char * ptr=buffer;
  ptr+=sprintf(ptr,"{");
  for (int i=0;i<4;i++)
  {
    ptr+=sprintf(ptr,"\"%s\":%f,",labels[i],state.temps[i]);
  } 
  
  ptr+=sprintf(ptr,"\"hw_valve_open\":%d,",state.hw_valve_open);
  ptr+=sprintf(ptr,"\"rad_valve_open\":%d,",state.rad_valve_open);
  ptr+=sprintf(ptr,"\"oil_flowing\":%d",state.oil_flowing);
  ptr+=sprintf(ptr,"}");
}

void wifi_scan()
{
    tft.setTextColor(TFT_GREEN, TFT_BLACK);
    tft.fillScreen(TFT_BLACK);
    tft.setTextDatum(MC_DATUM);
    tft.setTextSize(1);

    tft.drawString("Scan Network", tft.width() / 2, tft.height() / 2);

    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    delay(100);

    int16_t n = WiFi.scanNetworks();
    tft.fillScreen(TFT_BLACK);
    if (n == 0) {
        tft.drawString("no networks found", tft.width() / 2, tft.height() / 2);
    } else {
        tft.setTextDatum(TL_DATUM);
        tft.setCursor(0, 0);
        Serial.printf("Found %d net\n", n);
        for (int i = 0; i < n; ++i) {
            sprintf(buff,
                    "[%d]:%s(%d)",
                    i + 1,
                    WiFi.SSID(i).c_str(),
                    WiFi.RSSI(i));
            tft.println(buff);
        }
    }
    // WiFi.mode(WIFI_OFF);
}
void printAddress(DeviceAddress deviceAddress)
{ 
  for (uint8_t i = 0; i < 8; i++)
  {
    Serial.print("0x");
    if (deviceAddress[i] < 0x10) Serial.print("0");
    Serial.print(deviceAddress[i], HEX);
    if (i < 7) Serial.print(", ");
  }
  Serial.println("");
}
void get_temps(system_state_s * state)
{

    DeviceAddress Thermometer;
    //Serial.print("Requesting temperatures...");
    sensors.requestTemperatures(); // Send the command to get temperatures

    
    int sensorCount = sensors.getDeviceCount();
    Serial.printf("Found %d sensors:\n",sensorCount);

    char * bad_address="BAD_ADDRESS";

    for (int i=0;i<sensorCount;i++)
    {
      float temp=sensors.getTempCByIndex(i);
      sensors.getAddress(Thermometer, i);
      Serial.printf("\tSensor  : %d\n",i);
      Serial.print("\tAddress : ");
      printAddress(Thermometer);
      int sensor_index=sensor_index_from_address(Thermometer);
      if (sensor_index<0)
      {
        Serial.println("\t\tBAD_ADDRESS");
        g_temperatures[i]=-102.202;

      } else {
        Serial.printf("\tSensor  : %d\n",labels[sensor_index]);
        system_state.temps[sensor_index]=temp;
      }

      Serial.printf("\tTemp C  : %f\n\n\n",temp);

      g_temperatures[i]=temp;
    }

}


void draw_temp(int index,float temp)
{
  int vertical_pitch=20;
  float hotness=(temp-10)/50.0; // 10 degc->0 50 defC->1
  if (hotness<0)
  {
    hotness=0.0;
  }
  if (hotness>1.0)
  {
    hotness=1.0;
  }
  int top_position=index*vertical_pitch; // we have 130 pixels vertically, and index will be 0-5
  tft.setRotation(3);
 
  int red=int(31*hotness);
  int blue=int(31*(1-hotness));
  uint32_t temp_color=(red*0x0800 | blue) & 0xFFFF;
  int rect_width=int(hotness*133);
  tft.fillRect(0,top_position+1,133,vertical_pitch-2,0x7BEF);//ghost of bar in dark grey
  tft.fillRect(0,top_position+5,rect_width,int(vertical_pitch/2),temp_color);

  //Draw the temp on the bar
  tft.setTextColor(TFT_GREENYELLOW);
  tft.setTextSize(2);
  tft.setCursor(3, top_position+1);
  tft.printf("%6s %.1f",labels[index], temp);
  // tft.printf("%d", top_position);




}

void set_colours_bright()
{
  tft.setTextColor(TFT_WHITE,TFT_RED);
}
void set_colours_muted()
{
  tft.setTextColor(TFT_BLACK,TFT_DARKGREY);
}
void update_display()
{
  tft.setRotation(1); 
  tft.setTextColor(TFT_GREENYELLOW);
  tft.fillScreen(TFT_BLACK);
  for (int i=0;i<4;i++)
  {
    draw_temp(i,system_state.temps[i]);
  }
  tft.setTextColor(TFT_WHITE,TFT_BLACK);
  tft.setCursor(0,88);

  system_state.hw_valve_open?set_colours_bright():set_colours_muted();
  tft.printf("HW Valve : %s\n",system_state.hw_valve_open?"OPEN":"CLOSED");

  system_state.rad_valve_open?set_colours_bright():set_colours_muted();
  tft.printf("Rad Valve : %s\n",system_state.rad_valve_open?"OPEN":"CLOSED");

  tft.setCursor(165,40);
  tft.setTextColor(TFT_WHITE,TFT_BLACK);
  tft.print("Oil");
  tft.setCursor(155,60);
  if (system_state.oil_flowing)
  {
    set_colours_bright();
    tft.print("BURN");
  } else {
    set_colours_muted();
    tft.print("OFF");
  }


}

void setup_wifi()
{
  
  WiFi.onEvent([](WiFiEvent_t event) {
    Serial.printf("[WiFi Event] Event: %d\n", event);
  });
  WiFi.persistent(false);  // Prevents saving credentials in flash
  WiFi.mode(WIFI_OFF);
  delay(100);
  WiFi.setHostname(hostname);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  delay(200);


  // WiFi.config(local_IP, gateway, subnet, primaryDNS, secondaryDNS);

  WiFi.begin(wifi_ssid, wifi_password);
  delay(1000);
  Serial.printf("Connecting to: %s\n",wifi_ssid);
  Serial.println("");

  uint32_t wifi_timeout=millis()+WIFI_AT_BOOT_TIMEOUT_S*1000;

  // Wait for connection
  while (true)
  {
    printf("Wifi status: %d\n",WiFi.status());
    if (WiFi.status() == WL_CONNECTED)
    {
      Serial.println("\nWifi now connected");
      break;
    }
    if (millis()>wifi_timeout)
    {
      Serial.println("Pointless message saying we are restarting to have another go at connecting");
      ESP.restart();
    }
    
    delay(500);
    Serial.print(".");
  }

  Serial.println("");
  Serial.print("Connected to ");
  Serial.println(wifi_ssid);
  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());
}

void setup_server_stuff()
{
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *request) {
    request->send(200, "text/plain", "Hi. This is the hot water controller.\n"
                        "\tUse /update to install new firmware remotely\n"
                        "\tUse /restart to reboot the ESP\n");
  });



  server.on("/restart",HTTP_GET,[](AsyncWebServerRequest *request) {
    ESP.restart();
    request->send(200,"text/plain","Done");
    
  });





  ElegantOTA.begin(&server,ota_username,ota_password);    // Start AsyncElegantOTA
  server.begin();
  Serial.println("HTTP server started");
}

void setup()
{
    Serial.begin(115200);
    Serial.println("Start");

    // Set up the heat button pin
    pinMode(PIN_HEAT_BUTTON,INPUT_PULLUP);

    // Set up the relay pin
    pinMode(PIN_RELAY,OUTPUT);
    digitalWrite(PIN_RELAY,HEATER_OFF);

    // Set up the heat-button pin
    pinMode(PIN_HEAT_BUTTON,INPUT_PULLUP);

    // Set up the valve pins
    // Valve switches pull the pin to GND when the valve is open (active low)
    pinMode(PIN_HW_VALVE_OPEN,INPUT_PULLUP);
    pinMode(PIN_RAD_VALVE_OPEN,INPUT_PULLUP);
    pinMode(PIN_OIL_FLOW,INPUT_PULLDOWN);




    tft.init();
    tft.setRotation(1);
    tft.fillScreen(TFT_BLACK);
    tft.setTextSize(2);
    tft.setTextColor(TFT_GREEN);
    tft.setCursor(0, 0);
    tft.setTextDatum(MC_DATUM);
    tft.setTextSize(1);


    sensors.begin();

  setup_wifi();

  setup_server_stuff();
 


    
}



void loop()
{
    // if (btnCick) {
    //     showVoltage();
    // }
    // button_loop();
    
    //server_send_interval_s;
    int next_temperature_time=millis();
    while (true)
    {
      delay(100); // delay every loop - short because everthing sorts its own timing





      if (millis()>next_temperature_time)
      {
        Serial.println("Time to take the temperature again!");
        get_temps(&system_state);
        update_display(); // always update the display after a temperature read
        next_temperature_time=millis()+TEMP_INTERVAL_S*1000;

        // Sample the valve open states
        system_state.hw_valve_open=(digitalRead(PIN_HW_VALVE_OPEN)==LOW);
        system_state.rad_valve_open=(digitalRead(PIN_RAD_VALVE_OPEN)==LOW);
        system_state.oil_flowing=digitalRead(PIN_OIL_FLOW);
        Serial.printf("hw_valve_open = %d, rad_valve_open = %d\n",system_state.hw_valve_open,system_state.rad_valve_open);
        Serial.printf("oil_flowing = %d\n",system_state.oil_flowing);
        Serial.println(">>>>>>>>");
        system_state_as_json(json_buffer,system_state);
        Serial.println(json_buffer);


      }

      if (WiFi.status()!= WL_CONNECTED)
      {
        ESP.restart();
      }



      
    }
   



}