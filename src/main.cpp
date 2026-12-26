#include "Arduino.h"
#include "Audio.h"
#include "SPI.h"
#include "SD.h"
#include "FS.h"
#include "LiquidCrystal_I2C.h"

// SD Card I/O
#define SD_CS          5
#define SPI_MOSI      23
#define SPI_MISO      19
#define SPI_SCK       18

// NS4168 I/O (I2S audio amplifier module)
#define I2S_DOUT      22
#define I2S_BCLK      26
#define I2S_LRC       25

// Buttons
#define BTN_PREV    32
#define BTN_PLAY    33
#define BTN_NEXT    14
#define BTN_VOLUP   13
#define BTN_VOLDOWN 27

// LCD
#define LCD_SDA     21
#define LCD_SCL     17

Audio audio;
LiquidCrystal_I2C lcd(0x27, 16, 2);

// For Playlist
#define MAX_TRACKS 100
#define MUSIC_DIR "/Music"
String tracks[MAX_TRACKS];
int NUM_TRACKS = 0;

// For Playback
int currentTrack = 0;
bool isPlaying = false;
bool sdReady = false;

// ---------------- BUTTON TASK ----------------

enum Command {
    CMD_PREVIOUS,
    CMD_PLAY_PAUSE,
    CMD_NEXT,
    CMD_VOL_UP,
    CMD_VOL_DOWN
};

QueueHandle_t commandQueue;

void ButtonTask(void *parameter) {

    const int buttons[] = {
        BTN_PREV,
        BTN_PLAY,
        BTN_NEXT,
        BTN_VOLUP,
        BTN_VOLDOWN
    };

    const Command commands[] = {
        CMD_PREVIOUS,
        CMD_PLAY_PAUSE,
        CMD_NEXT,
        CMD_VOL_UP,
        CMD_VOL_DOWN
    };

    bool lastState[] = {HIGH, HIGH, HIGH, HIGH, HIGH};
    uint32_t lastChange[] = {0, 0, 0, 0, 0};

    while (true) {

        for (int i = 0; i < 5; i++) {

            bool currentState = digitalRead(buttons[i]);

            if (currentState != lastState[i]) {
                lastChange[i] = millis();
                lastState[i] = currentState;
            }

            // Debounce and detect button press
            if (currentState == LOW &&
                millis() - lastChange[i] > 30) {

                xQueueSend(commandQueue, &commands[i], 0);

                // Wait for release
                while (digitalRead(buttons[i]) == LOW) {
                    vTaskDelay(pdMS_TO_TICKS(10));
                }

                lastState[i] = HIGH;
                lastChange[i] = millis();
            }
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// ---------------- LCD TASK ----------------

struct DisplayState {
    char title[17];
    int track;
    bool playing;
};

QueueHandle_t displayQueue;

void publishDisplay() {

    DisplayState state = {};

    if (NUM_TRACKS > 0) {

        String filename = tracks[currentTrack];

        int slash = filename.lastIndexOf('/');
        filename = filename.substring(slash + 1);

        snprintf(state.title, sizeof(state.title),
                 "%.16s", filename.c_str());

        state.track = currentTrack + 1;
    }
    else {
        snprintf(state.title, sizeof(state.title),
                 "No MP3 files");

        state.track = 0;
    }

    state.playing = isPlaying;

    xQueueOverwrite(displayQueue, &state);
}

void LCDTask(void *parameter) {

    Wire.begin(LCD_SDA, LCD_SCL);

    lcd.init();
    lcd.backlight();

    DisplayState state;

    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("MP3 Player");
    lcd.setCursor(0, 1);
    lcd.print("Initializing...");

    while (true) {

        if (xQueueReceive(displayQueue,
                          &state,
                          portMAX_DELAY) == pdTRUE) {

            lcd.clear();

            lcd.setCursor(0, 0);
            lcd.print("Track ");
            lcd.print(state.track);
            lcd.print("/");
            lcd.print(NUM_TRACKS);


            lcd.setCursor(0, 1);
            lcd.print(state.title);

            // Playback state can be shown on next update
        }
    }
}

// ---------------- PLAYER TASK ----------------

void loadPlaylist() {

    NUM_TRACKS = 0;

    File directory = SD.open(MUSIC_DIR);

    if (!directory || !directory.isDirectory()) {
        Serial.println("Music directory not found!");
        return;
    }

    File file = directory.openNextFile();

    while (file && NUM_TRACKS < MAX_TRACKS) {

        if (!file.isDirectory()) {

            String filename = String(file.name());
            filename.toLowerCase();

            if (filename.endsWith(".mp3")) {

                String path = String(MUSIC_DIR) + "/" +
                              String(file.name());

                tracks[NUM_TRACKS] = path;

                Serial.println(tracks[NUM_TRACKS]);

                NUM_TRACKS++;
            }
        }

        file.close();
        file = directory.openNextFile();
    }

    directory.close();

    Serial.printf("Found %d MP3 files\n", NUM_TRACKS);
}

void playTrack(int index) {

    if (!sdReady || NUM_TRACKS == 0) return;

    currentTrack = (index + NUM_TRACKS) % NUM_TRACKS;

    audio.stopSong();

    bool started = audio.connecttoFS(
        SD,
        tracks[currentTrack].c_str()
    );

    isPlaying = started;

    Serial.printf("Playing: %s\n",
                  tracks[currentTrack].c_str());
}

void PlayerTask(void *parameters){
    pinMode(SD_CS, OUTPUT);
    digitalWrite(SD_CS, HIGH);

    SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);

    sdReady = SD.begin(SD_CS, SPI);

    if (!sdReady) {
        Serial.println("SD initialization failed!");
    }


    audio.setPinout(I2S_BCLK, I2S_LRC, I2S_DOUT);
    audio.setVolume(5);

    if (sdReady) {
        loadPlaylist();
    }

    if (sdReady && NUM_TRACKS > 0) {
        playTrack(0);
    }

    Command command;

    while(1){
         while (xQueueReceive(commandQueue,
                             &command, 0) == pdTRUE) {

            switch (command) {

                case CMD_PREVIOUS:
                    playTrack(currentTrack - 1);
                    Serial.println("Previous track");
                    break;

                case CMD_NEXT:
                    playTrack(currentTrack + 1);
                    Serial.println("Next track");
                    break;

                case CMD_PLAY_PAUSE:
                    audio.pauseResume();
                    isPlaying = !isPlaying;
                    Serial.println(isPlaying ? "Playing" : "Paused");
                    break;

                case CMD_VOL_UP:
                    audio.setVolume(audio.getVolume() + 1);
                    Serial.println("Volume up");
                    break;

                case CMD_VOL_DOWN:
                    audio.setVolume(audio.getVolume() - 1);
                    Serial.println("Volume down");
                    break;
            }
        }
        publishDisplay();
        audio.loop();
        
        vTaskDelay(pdMS_TO_TICKS(1));
    }

}

void setup() {
    Serial.begin(115200);

    pinMode(BTN_PREV, INPUT_PULLUP);
    pinMode(BTN_PLAY, INPUT_PULLUP);
    pinMode(BTN_NEXT, INPUT_PULLUP);
    pinMode(BTN_VOLUP, INPUT_PULLUP);
    pinMode(BTN_VOLDOWN, INPUT_PULLUP);

    commandQueue = xQueueCreate(8, sizeof(Command));
    displayQueue = xQueueCreate(1, sizeof(DisplayState));

    if (!commandQueue || !displayQueue) {
        Serial.println("Queue creation failed!");
        while (true) vTaskDelay(portMAX_DELAY);
    }

/*     xTaskCreatePinnedToCore(
        PlayerTask,
        "PlayerTask",
        8192, //Memory stack size in bytes
        NULL, // Task input parameter
        3, // Priority, 1 is lowest, configMAX_PRIORITIES - 1 is highest
        NULL, // Task handle
        1 // Core where the task should run
    ); */

    xTaskCreatePinnedToCore(
        PlayerTask,
        "PlayerTask",
        8192,
        NULL, 
        3, 
        NULL, 
        1 
    );

    xTaskCreatePinnedToCore(
        ButtonTask,
        "ButtonTask",
        3072,
        NULL,
        2,
        NULL,
        0
    );

    xTaskCreatePinnedToCore(
        LCDTask,
        "LCDTask",
        4096,
        NULL,
        1,
        NULL,
        0
    );

}

void loop(){
    vTaskDelay(portMAX_DELAY);
}

// optional
void audio_info(const char *info){
    Serial.print("info        "); Serial.println(info);
}
void audio_id3data(const char *info){  //id3 metadata
    Serial.print("id3data     ");Serial.println(info);
}
void audio_eof_mp3(const char *info){  //end of file
    Serial.print("eof_mp3     ");Serial.println(info);
}