#include "RMaker.h"
#include "WiFi.h"
#include <network_provisioning/manager.h>
#include <network_provisioning/scheme_softap.h>

const char *SERVICE_NAME = "PROV_XIAO_SWITCH";
const char *POP_PIN = "12345678";  // PIN for pairing with ESP RainMaker app

// name of switches how they appear in google home
const char *NAME_CH1 = "Bambu Light";
const char *NAME_CH2 = "Bambu Extruder Fan";

const int PIN_MOSFET_1 = 2;
const int PIN_MOSFET_2 = 3;
const int PIN_LED_WIFI = 5;
const int PIN_SW_1 = 4;
const int PIN_SW_2 = 6;

const int PWM_FREQ = 1000;            // 1 kHz (plynulé stmívání bez blikání)
const int PWM_RESOLUTION = 8;         // 8-bit (0 - 255)
const unsigned long FADE_INTERVAL = 4; // 4 ms na krok (~1 s pro 0 -> 100 %)

static LightBulb *my_light = NULL;
static Switch *my_fan = NULL;

bool stateCh1 = false;
int brightnessCh1 = 100;
int currentDuty = 0;
int targetDuty = 0;
unsigned long lastFadeTime = 0;

bool stateCh2 = false;
int lastSw1State = HIGH;
int lastSw2State = HIGH;

void updateTargetDuty() {
  targetDuty = stateCh1 ? map(brightnessCh1, 0, 100, 0, 255) : 0;
}

void handleLightFade() {
  if (currentDuty == targetDuty) return;

  unsigned long now = millis();
  if (now - lastFadeTime >= FADE_INTERVAL) {
    lastFadeTime = now;
    if (currentDuty < targetDuty) {
      currentDuty++;
    } else if (currentDuty > targetDuty) {
      currentDuty--;
    }
    ledcWrite(PIN_MOSFET_1, currentDuty);
  }
}

void sysProvEvent(arduino_event_t *sys_event) {
  switch (sys_event->event_id) {
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      Serial.print("Wi-Fi pripojeno, IP: ");
      Serial.println(WiFi.localIP());
      digitalWrite(PIN_LED_WIFI, LOW);
      break;
    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      Serial.println("Wi-Fi odpojeno.");
      digitalWrite(PIN_LED_WIFI, HIGH);
      break;
    default:
      break;
  }
}

void write_callback(Device *device, Param *param, const param_val_t val, void *priv_data, write_ctx_t *ctx) {
  const char *device_name = device->getDeviceName();
  const char *param_name = param->getParamName();

  if (strcmp(device_name, NAME_CH1) == 0) {
    if (strcmp(param_name, ESP_RMAKER_DEF_POWER_NAME) == 0) {
      stateCh1 = val.val.b;
      updateTargetDuty();
      param->updateAndReport(val);
    } else if (strcmp(param_name, ESP_RMAKER_DEF_BRIGHTNESS_NAME) == 0) {
      brightnessCh1 = val.val.i;
      if (brightnessCh1 > 0 && !stateCh1) {
        stateCh1 = true;
        my_light->updateAndReportParam(ESP_RMAKER_DEF_POWER_NAME, true);
      }
      updateTargetDuty();
      param->updateAndReport(val);
    }
  } else if (strcmp(device_name, NAME_CH2) == 0) {
    if (strcmp(param_name, ESP_RMAKER_DEF_POWER_NAME) == 0) {
      stateCh2 = val.val.b;
      digitalWrite(PIN_MOSFET_2, stateCh2 ? HIGH : LOW);
      param->updateAndReport(val);
    }
  }
}

void startSoftApProvisioning() {
  network_prov_mgr_config_t config = {
    .scheme = network_prov_scheme_softap,
    .scheme_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE
  };
  network_prov_mgr_init(config);

  bool provisioned = false;
  network_prov_mgr_is_wifi_provisioned(&provisioned);

  if (!provisioned) {
    network_prov_mgr_start_provisioning(
      NETWORK_PROV_SECURITY_1,
      (const void *)POP_PIN,
      SERVICE_NAME,
      NULL
    );

    Serial.println("\n--- PAROVANI ESP RAINMAKER (Wi-Fi SoftAP) ---");
    Serial.printf("Wi-Fi sit: %s | PIN: %s\n", SERVICE_NAME, POP_PIN);
    Serial.println("Otevri odkaz a naskenuj QR kod v aplikaci:");
    Serial.printf("https://rainmaker.espressif.com/qrcode.html?data={\"ver\":\"v1\",\"name\":\"%s\",\"pop\":\"%s\",\"transport\":\"softap\"}\n\n", SERVICE_NAME, POP_PIN);
  } else {
    Serial.println("Zarizeni je jiz sparovane, pripojuji k ulozene Wi-Fi...");
    network_prov_mgr_deinit();
    WiFi.begin();
  }
}

void setup() {
  Serial.begin(115200);
  delay(1500);

  // PWM výstup pro kanál 1 (LED s fade efektem)
  ledcAttach(PIN_MOSFET_1, PWM_FREQ, PWM_RESOLUTION);
  ledcWrite(PIN_MOSFET_1, 0);

  // Klasický ON/OFF výstup pro kanál 2 (ventilátor) a Wi-Fi LED
  pinMode(PIN_MOSFET_2, OUTPUT);
  pinMode(PIN_LED_WIFI, OUTPUT);
  digitalWrite(PIN_MOSFET_2, LOW);
  digitalWrite(PIN_LED_WIFI, HIGH);

  pinMode(PIN_SW_1, INPUT_PULLUP);
  pinMode(PIN_SW_2, INPUT_PULLUP);
  lastSw1State = digitalRead(PIN_SW_1);
  lastSw2State = digitalRead(PIN_SW_2);

  WiFi.mode(WIFI_STA);
  WiFi.onEvent(sysProvEvent);

  Node my_node = RMaker.initNode("XIAO 2CH Switch");

  my_light = new LightBulb(NAME_CH1, NULL, false);
  Param brightness_param(
    ESP_RMAKER_DEF_BRIGHTNESS_NAME,
    ESP_RMAKER_PARAM_BRIGHTNESS,
    value(brightnessCh1),
    PROP_FLAG_READ | PROP_FLAG_WRITE
  );
  brightness_param.addBounds(value(0), value(100), value(1));
  brightness_param.addUIType(ESP_RMAKER_UI_SLIDER);
  my_light->addParam(brightness_param);

  my_fan = new Switch(NAME_CH2, NULL, false);

  my_light->addCb(write_callback);
  my_fan->addCb(write_callback);

  my_node.addDevice(*my_light);
  my_node.addDevice(*my_fan);

  RMaker.enableOTA(OTA_USING_TOPICS);
  RMaker.enableTZService();
  RMaker.start();

  startSoftApProvisioning();
}

void loop() {
  handleLightFade();

  if (WiFi.status() == WL_CONNECTED) {
    digitalWrite(PIN_LED_WIFI, LOW);
  } else {
    digitalWrite(PIN_LED_WIFI, HIGH);
  }

  int currentSw1 = digitalRead(PIN_SW_1);
  if (currentSw1 != lastSw1State) {
    delay(50);
    if (digitalRead(PIN_SW_1) == currentSw1) {
      lastSw1State = currentSw1;
      stateCh1 = !stateCh1;
      updateTargetDuty();
      my_light->updateAndReportParam(ESP_RMAKER_DEF_POWER_NAME, stateCh1);
    }
  }

  int currentSw2 = digitalRead(PIN_SW_2);
  if (currentSw2 != lastSw2State) {
    delay(50);
    if (digitalRead(PIN_SW_2) == currentSw2) {
      lastSw2State = currentSw2;
      stateCh2 = !stateCh2;
      digitalWrite(PIN_MOSFET_2, stateCh2 ? HIGH : LOW);
      my_fan->updateAndReportParam(ESP_RMAKER_DEF_POWER_NAME, stateCh2);
    }
  }
}