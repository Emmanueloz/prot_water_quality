#include <Arduino.h>
// Sensores
#include "Sensors/TurbidityReadingSensor.h"
#include "Sensors/PhReadingSensor.h"
#include "Sensors/TotalDissolvedSolids.h"
#include "Sensors/ColorTCS3200.h"
#include "Sensors/TemperatureReadingSensor.h"
#include "Sensors/ConductivityReadingSensor.h"

// Estados del sistema
#include "StateManager.h"
#include "CommandManager.h"
#include "ConfigStoredROM.h"
#include "SerialComm.h"

// --- PINES ---
// Analog
const int ANALOG_PIN_TURBIDITY = A1;
const int ANALOG_PIN_TDS = A0;
const int ANALOG_PIN_PH = A8;
const int ANALOG_PIN_CONDUCTIVITY = A3;
// Digital Sensores
const uint8_t DIGITAL_PIN_TEMP = 2;
const uint8_t DIGITAL_PIN_S0_COLOR = 8;
const uint8_t DIGITAL_PIN_S1_COLOR = 9;
const uint8_t DIGITAL_PIN_S2_COLOR = 10;
const uint8_t DIGITAL_PIN_S3_COLOR = 11;
const uint8_t DIGITAL_PIN_OUT_COLOR = 12;

// Botones
const uint8_t BUTTON_BT_PIN = 22;   // Botón Bluetooth
const uint8_t BUTTON_READ_PIN = 23; // Botón Lectura

// LEDs (NUEVO)
const uint8_t LED_BT_PIN = 24;   // LED Feedback Bluetooth
const uint8_t LED_READ_PIN = 25; // LED Feedback Lectura

// Constantes
const int WAIT_TIME = 5000;
const unsigned long DEBOUNCE_DELAY = 50;

// Variables botón Bluetooth
bool bluetoothEnabled = false;
bool bluetoothConnecting = false;
int btState = HIGH;
int lastBtReading = HIGH;
unsigned long lastBtDebounceTime = 0;

// Variables parpadeo LED
unsigned long lastBlinkTime = 0;
const unsigned long BLINK_INTERVAL = 500;
bool blinkState = LOW;

// Variables botón Lecturas
bool sensorsEnabled = false;
int readState = HIGH;
int lastReadReading = HIGH;
unsigned long lastReadDebounceTime = 0;

// Variables generales
unsigned long lastTime = 0;
unsigned int readings = 1;

// Instancias de los sensores
ColorTCS3200 sensorColor(DIGITAL_PIN_S0_COLOR, DIGITAL_PIN_S1_COLOR, DIGITAL_PIN_S2_COLOR, DIGITAL_PIN_S3_COLOR, DIGITAL_PIN_OUT_COLOR);
ConductivityReadingSensor sensorConductivity(ANALOG_PIN_CONDUCTIVITY);
PhReadingSensor sensorPH(ANALOG_PIN_PH);
TotalDissolvedSolids sensorTDS(ANALOG_PIN_TDS);
TemperatureReadingSensor sensorTemperature(DIGITAL_PIN_TEMP);
TurbidityReadingSensor sensorTurbidity(ANALOG_PIN_TURBIDITY);

SerialComm comm(Serial2);

// Función auxiliar para actualizar LEDs
void updateLedForReading()
{
    digitalWrite(LED_READ_PIN, sensorsEnabled ? HIGH : LOW);
}
void manageBluetoothLed()
{
    if (bluetoothConnecting)
    {
        if (millis() - lastBlinkTime >= BLINK_INTERVAL)
        {
            lastBlinkTime = millis();
            blinkState = !blinkState;
            digitalWrite(LED_BT_PIN, blinkState ? HIGH : LOW);
        }
    }
    else
    {
        digitalWrite(LED_BT_PIN, bluetoothEnabled ? HIGH : LOW);
    }
}

void preReading()
{
    Config config = ConfigStoredROM::getConfig();
    Serial.println("Initializing");
    if (!ConfigStoredROM::isValidJWT(config.apiKey, sizeof(config.apiKey)))
    {
        Serial.println("Invalid or missing API key");
        comm.send("command=failed,reason=invalidApiKey");
        StateManager::setState(CONFIGURE);
        // Si falla la validación, apagamos el modo lectura y el LED
        sensorsEnabled = false;
        updateLedForReading();
    }
    else if (!ConfigStoredROM::isValidFloat(config.calibrationVol4) || !ConfigStoredROM::isValidFloat(config.calibrationVol6))
    {
        Serial.println("No calibration");
        comm.send("command=failed,reason=noCalibration");
        StateManager::setState(CONFIGURE);
        sensorsEnabled = false;
        updateLedForReading();
    }
    else if (
        !ConfigStoredROM::isValidString(config.wifiSSID, sizeof(config.wifiSSID)) ||
        !ConfigStoredROM::isValidString(config.wifiPassword, sizeof(config.wifiPassword)))
    {
        Serial.println("No WiFi");
        comm.send("command=failed,reason=noWiFi");
        StateManager::setState(CONFIGURE);
        sensorsEnabled = false;
        updateLedForReading();
    }
    else
    {
        sensorPH.setVoltage(VOL_4, config.calibrationVol4);
        sensorPH.setVoltage(VOL_6, config.calibrationVol6);
        sensorPH.calculateCalibration();
        Config config = ConfigStoredROM::getConfig();
        String apiKey = config.apiKey;
        String wifiSSID = config.wifiSSID;
        String wifiPassword = config.wifiPassword;

        comm.send("command=connectInit,apiKey=" + String(apiKey) + ",ssid=" + wifiSSID + ",password=" + wifiPassword);
        lastTime = millis();
    }

    Serial.print("State: ");
    Serial.println(StateManager::getStateString());
}

void setup()
{
    Serial.begin(115200);
    sensorTurbidity.setup();
    sensorConductivity.setup();
    sensorColor.setup();
    sensorTemperature.begin();
    comm.begin(9600);

    // Configuración botones (Recomendado INPUT si usas resistencias externas,
    // pero INPUT_PULLUP funciona igual)
    pinMode(BUTTON_BT_PIN, INPUT_PULLUP);
    pinMode(BUTTON_READ_PIN, INPUT_PULLUP);

    // Configuración LEDs (NUEVO)
    pinMode(LED_BT_PIN, OUTPUT);
    pinMode(LED_READ_PIN, OUTPUT);

    // Estado inicial LEDs apagados
    digitalWrite(LED_BT_PIN, LOW);
    digitalWrite(LED_READ_PIN, LOW);
    // 1. Esperamos un instante para que el voltaje se estabilice tras el encendido
    delay(100);

    // 2. Forzamos la lectura del estado REAL actual de los botones
    int currentBt = digitalRead(BUTTON_BT_PIN);
    int currentRead = digitalRead(BUTTON_READ_PIN);

    // 3. Sincronizamos las variables de lógica para que coincidan con la realidad
    // Así, si arranca presionado o con ruido, no hay "cambio" de estado.
    btState = currentBt;
    lastBtReading = currentBt;

    readState = currentRead;
    lastReadReading = currentRead;

    Serial.println("Getting started");
}

void handleBluetoothButtonPress()
{
    // Si ya está habilitado o conectando, lo deshabilitamos
    if (bluetoothEnabled || bluetoothConnecting)
    {
        Serial.println("Bluetooth button pressed -> disabling Bluetooth");
        bluetoothConnecting = false;
        bluetoothEnabled = false;
        comm.send("command=disconnectBluetooth");
        comm.send("command=bluetoothState,off");
    }
    else
    {
        // Si está deshabilitado, iniciamos conexión
        Serial.println("Bluetooth button pressed -> enabling Bluetooth (connecting)");
        bluetoothConnecting = true;
        bluetoothEnabled = false; // Aún no está habilitado oficialmente
        comm.send("command=connectBluetooth");
    }
}

void handleReadingButtonPress()
{
    sensorsEnabled = !sensorsEnabled;
    updateLedForReading();

    if (sensorsEnabled)
    {
        Serial.println("Reading button pressed -> enabling sensor readings");
        preReading();
    }
    else
    {
        Serial.println("Reading button pressed -> disabling sensor readings");
        StateManager::setState(CONFIGURE);
        readings = 1;
        comm.send("command=seenFinished");
    }
}

void checkButtons()
{
    // ---- Bluetooth button ----
    int readingBt = digitalRead(BUTTON_BT_PIN);

    if (readingBt != lastBtReading)
    {
        lastBtDebounceTime = millis();
    }

    if ((millis() - lastBtDebounceTime) > DEBOUNCE_DELAY)
    {
        if (readingBt != btState)
        {
            btState = readingBt;
            if (btState == LOW)
            {
                handleBluetoothButtonPress();
            }
        }
    }
    lastBtReading = readingBt;

    // ---- Reading button ----
    int readingRead = digitalRead(BUTTON_READ_PIN);

    if (readingRead != lastReadReading)
    {
        lastReadDebounceTime = millis();
    }

    if ((millis() - lastReadDebounceTime) > DEBOUNCE_DELAY)
    {
        if (readingRead != readState)
        {
            readState = readingRead;
            if (readState == LOW)
            {
                handleReadingButtonPress();
            }
        }
    }
    lastReadReading = readingRead;
}

void configure(Command *response, int count)
{
    if (Serial.available() || count > 0)
    {
        Command command;
        if (count > 0)
        {
            command.name = response[0].name;
            command.value = response[0].value;
        }
        else
        {
            command = CommandManager::getCommand();
        }

        if (command.name == "getConfig")
        {
            // ... (resto del código getConfig igual) ...
            Serial.println("Config");
            Config config = ConfigStoredROM::getConfig();
            // ... (impresiones serial) ...
            comm.send("command=sendBluetooth,apiKey=" + String(config.apiKey) + ",calibrationVol4=" + String(config.calibrationVol4) +
                      ",calibrationVol6=" + String(config.calibrationVol6) + ",wifiSSID=" + String(config.wifiSSID) +
                      ",wifiPassword=" + String(config.wifiPassword) + ",state=" + String(StateManager::getStateString()));
        }
        else if (command.name == "resultCalibration")
        {
            Serial.print("Result Calibration: ");
            Serial.println(sensorPH.resultCalibration());
            comm.send("resultCalibration=" + String(sensorPH.resultCalibration()));
        }
        else if (command.name == "connectBluetooth")
        {
            Serial.println("Connecting to Bluetooth");
            comm.send("command=connectBluetooth");
        }
        else if (command.name == "reading")
        {
            Serial.println("Reading started");
            sensorsEnabled = true; // Sincronizar estado
            updateLedForReading(); // Encender LED
            preReading();
        }
        // ... (resto de comandos de calibración igual) ...
        else if (command.name == "phCalibrateVol4")
        {
            float voltage = sensorPH.calibrate(VOL_4);
            ConfigStoredROM::setCalibrationVol4(voltage);
        }
        else if (command.name == "phCalibrateVol6")
        {
            float voltage = sensorPH.calibrate(VOL_6);
            ConfigStoredROM::setCalibrationVol6(voltage);
        }
        else if (command.name == "phSetVol4")
        {
            sensorPH.setVoltage(VOL_4, command.value.toFloat());
            ConfigStoredROM::setCalibrationVol4(command.value.toFloat());
        }
        else if (command.name == "phSetVol6")
        {
            sensorPH.setVoltage(VOL_6, command.value.toFloat());
            ConfigStoredROM::setCalibrationVol6(command.value.toFloat());
        }
        else if (command.name == "setApiKey")
        {
            ConfigStoredROM::setApiKey(command.value);
        }
        else if (command.name == "setWifiSsid")
        {
            ConfigStoredROM::setWifiSSID(command.value);
        }
        else if (command.name == "setWifiPassword")
        {
            ConfigStoredROM::setWifiPassword(command.value);
        }
    }
}

void reading(Command *response, int count)
{
    if (Serial.available() || count > 0)
    {
        Command command;
        if (count > 0)
        {
            command.name = response[0].name;
            command.value = response[0].value;
        }
        else
        {
            command = CommandManager::getCommand();
        }
        if (command.name == "readingFinished")
        {
            Serial.println("Reading finished");
            StateManager::setState(CONFIGURE);
            comm.send("command=seenFinished");
            readings = 1;

            // ACTUALIZACIÓN IMPORTANTE:
            // Si el servidor termina la lectura, apagamos el flag y el LED
            sensorsEnabled = false;
            updateLedForReading();
            return;
        }
    }

    if (millis() - lastTime > WAIT_TIME)
    {
        lastTime = millis();

        Serial.println("Reading " + String(readings));

        // Lectura de sensores
        RGB color = sensorColor.getRGB();
        float conductivity = sensorConductivity.getReadingFloat();
        float ph = sensorPH.getReadingFloat();
        float temperature = sensorTemperature.getReadingFloat();
        float tds = sensorTDS.getReadingFloat(temperature);
        float turbidity = sensorTurbidity.getReadingFloat();

        String recordMessage = "command=seen,colorR=" + String(color.r) +
                               ",colorG=" + String(color.g) +
                               ",colorB=" + String(color.b) +
                               ",conductivity=" + String(conductivity) +
                               ",ph=" + String(ph) +
                               ",temperature=" + String(temperature) +
                               ",tds=" + String(tds) +
                               ",turbidity=" + String(turbidity);

        comm.send(recordMessage);
        readings++;
    }
}

void handleResponse(Command *response, int count)
{
    for (int i = 0; i < count; i++)
    {
        String key = response[i].name;
        String value = response[i].value;

        if (key == "response")
        {
            if (value == "seenSuccess")
            {
                Serial.println("Reading successful");
            }
            else if (value == "seenError")
            {
                Serial.println("Reading error");
                StateManager::setState(CONFIGURE);
                sensorsEnabled = false; // Error fatal, apagar flag
                updateLedForReading();  // Apagar LED
            }
            else if (value == "connecting")
            {
                Serial.println("Connecting to WiFi");
            }
            else if (value == "connectWifiSuccess")
            {
                Serial.println("Connected WiFi successfully");
            }
            else if (value == "connectingSocket")
            {
                Serial.println("Connecting to socket");
            }
            else if (value == "socketConnected")
            {
                if (sensorsEnabled)
                {
                    Serial.println("Connected to socket");
                    StateManager::setState(READING);
                }
                else
                {
                    Serial.println("Socket connected but ignored (sensors disabled by user)");
                    comm.send("command=seenFinished");
                    StateManager::setState(CONFIGURE);
                }
            }
            else if (value == "bluetoothOn")
            {
                Serial.println("Bluetooth enabled");
                bluetoothConnecting = false;
                bluetoothEnabled = true;
            }
            else if (value == "bluetoothOff")
            {
                Serial.println("Bluetooth disabled");
                bluetoothConnecting = false;
                bluetoothEnabled = false;
            }
            else if (value == "connectWifiError")
            {
                Serial.println("WiFi connection error");
                StateManager::setState(CONFIGURE);
                sensorsEnabled = false;
                updateLedForReading();
            }
            else if (value == "socketDisconnected")
            {
                Serial.println("Disconnected from socket");
                StateManager::setState(CONFIGURE);
                // Si se desconecta el socket, asumimos que se para la lectura
                sensorsEnabled = false;
                updateLedForReading();
            }
            else if (value == "connectError")
            {
                Serial.println("Connection error");
                StateManager::setState(CONFIGURE);
                sensorsEnabled = false;
                updateLedForReading();
            }
        }
    }
}

void loop()
{
    manageBluetoothLed();
    checkButtons();

    Command response[MAX_PAIRS];
    int count = comm.receive(response);

    handleResponse(response, count);

    switch (StateManager::getState())
    {
    case CONFIGURE:
        configure(response, count);
        break;
    case READING:
        reading(response, count);
        break;
    }
}