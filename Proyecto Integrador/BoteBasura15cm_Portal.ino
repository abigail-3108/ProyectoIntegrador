#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <ESP32Servo.h>
#include <Preferences.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

const int PIN_BUZZER = 14;
const int PIN_SERVO = 4;
const int PIN_TRIG_TACHO = 25;
const int PIN_ECHO_TACHO = 26;
const int PIN_TRIG_MANO = 27;
const int PIN_ECHO_MANO = 18;
const int PIN_SDA_LCD = 23;
const int PIN_SCL_LCD = 19;
const int PIN_LED = 15;
const int PIN_MQ4_DO = 13;

// Tacho nuevo: 30 cm de profundidad. Se considera lleno a 2 cm del sensor.
const float DISTANCIA_VACIO = 30.0f;
const float DISTANCIA_LLENO = 2.0f;
const float DISTANCIA_APERTURA = 15.0f;
const int ANGULO_CERRADO = 0;
const int ANGULO_ABIERTO = 90;
const unsigned long RETARDO_CIERRE = 3000UL;
const unsigned long ASENTAR_TAPA_MS = 400UL;
const unsigned long GAS_IGNORAR_MS = 10000UL;

// MQ-4: si tu modulo entrega el DO al reves, cambia esto a false.
const bool MQ4_ACTIVO_BAJO = true;

// Red WiFi existente a la que se conecta el ESP32 como cliente.
const char *NOMBRE_WIFI = "BASURA/WIFI";
const char *CLAVE_WIFI = "MEGABASURA2026";
const char *NOMBRE_MDNS = "smartclean";

unsigned long ultimoIntentoWifi = 0;
bool wifiAvisada = false;
bool mdnsIniciado = false;

LiquidCrystal_I2C pantalla(0x27, 16, 2);
Servo servoTapa;
WebServer server(80);
Preferences preferencias;

float distanciaTacho = -1.0f;
float distanciaMano = -1.0f;
int porcentaje = 0;
bool lecturaValida = false;
bool tachoLleno = false;
bool tachoVacio = false;
bool tapaAbierta = false;
bool turnoMano = false;
bool gasDetectado = false;
int gasRaw = -1;
int gasContador = 0;
unsigned long contadorAperturas = 0;
unsigned long ultimaPresencia = 0;
unsigned long ultimaMedicion = 0;
unsigned long ultimaGas = 0;
unsigned long ultimoCierre = 0;
uint8_t fallosNivel = 0;

enum PatronSonido : uint8_t {
  P_NINGUNO,
  P_PRUEBA,
  P_DOBLE,
  P_INTERMITENTE,
  P_CONTINUO,
  P_CUCARACHA,
  P_RETRO,
  P_FUNK
};

PatronSonido patronActual = P_NINGUNO;
bool patronRepetir = false;
bool patronEsAuto = false;
uint8_t pasoPatron = 0;
unsigned long inicioPaso = 0;
bool buzzerEncendido = false;
bool silencioAuto = false;
bool buzzerPasivo = true;
const uint16_t BUZZER_FRECUENCIA = 2700;

const char PAGINA[] PROGMEM = R"HTML(
<!doctype html><html lang="es"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Bote de basura</title><style>
body{font-family:Arial,sans-serif;text-align:center;background:#edf2f7;padding:20px;color:#172033}
main{max-width:460px;margin:auto;background:white;padding:24px;border-radius:16px;box-shadow:0 4px 18px #0002}
#estado{padding:18px;color:white;background:#64748b;border-radius:8px}
progress{width:100%;height:28px}p{line-height:1.5}.dato{font-size:1.2em}
</style></head><body><main><h1>Bote de basura</h1>
<h2 id="estado">Conectando...</h2><p id="distancia" class="dato">Distancia: -- cm</p>
<progress id="barra" max="100" value="0"></progress><h2 id="nivel">--%</h2>
<p id="tapa">Tapa: --</p><p id="mano">Sensor de acercamiento: --</p>
<p id="aperturas" class="dato">Aperturas: --</p><p id="gas">Gas: --</p>
<p>Profundidad configurada: 30 cm</p></main><script>
async function actualizar(){const e=document.getElementById('estado'),d=document.getElementById('distancia'),n=document.getElementById('nivel'),b=document.getElementById('barra'),t=document.getElementById('tapa'),m=document.getElementById('mano'),a=document.getElementById('aperturas'),g=document.getElementById('gas');
try{const r=await fetch('/datos',{cache:'no-store'});if(!r.ok)throw Error();const x=await r.json();
e.textContent=!x.valida?'SIN LECTURA':x.lleno?'¡TACHO LLENO!':x.vacio?'TACHO VACIO':'ESPACIO DISPONIBLE';
e.style.background=!x.valida?'#64748b':x.lleno?'#ef4444':x.vacio?'#22c55e':'#d97706';
d.textContent='Distancia: '+(x.valida?x.distancia.toFixed(1)+' cm':'-- cm');n.textContent=x.valida?x.porcentaje+'%':'--%';b.value=x.valida?x.porcentaje:0;
t.textContent='Tapa: '+(x.tapaAbierta?'ABIERTA':'CERRADA');m.textContent='Acercamiento: '+(x.distanciaMano===null?'sin eco':x.distanciaMano.toFixed(1)+' cm');
a.textContent='Aperturas: '+(x.aperturas??0);g.textContent='Gas: '+(x.gas?'ALERTA':'OK');g.style.color=x.gas?'#ef4444':'#16a34a';
}catch(err){e.textContent='SIN CONEXION';e.style.background='#64748b';d.textContent='Distancia: -- cm';n.textContent='--%';b.value=0;t.textContent='Tapa: --';m.textContent='Acercamiento: --';a.textContent='Aperturas: --';g.textContent='Gas: --';g.style.color='';}
setTimeout(actualizar,1000);}actualizar();</script></body></html>
)HTML";

float medirUltrasonico(int pinTrig, int pinEcho) {
  digitalWrite(pinTrig, LOW);
  delayMicroseconds(3);
  digitalWrite(pinTrig, HIGH);
  delayMicroseconds(10);
  digitalWrite(pinTrig, LOW);
  const unsigned long duracion = pulseIn(pinEcho, HIGH, 30000UL);
  if (duracion == 0) return -1.0f;
  return duracion * 0.0343f / 2.0f;
}

void moverTapa(bool abrir) {
  const bool estabaAbierta = tapaAbierta;
  servoTapa.write(abrir ? ANGULO_ABIERTO : ANGULO_CERRADO);
  tapaAbierta = abrir;

  if (abrir && !estabaAbierta) {
    ++contadorAperturas;
    preferencias.putULong("abiertas", contadorAperturas);
  }
  if (!abrir) ultimoCierre = millis();
}

void medirNivelTacho() {
  // Con la tapa abierta el sensor apunta a otro lado: conservar la ultima lectura.
  if (tapaAbierta) return;
  if (millis() - ultimoCierre < ASENTAR_TAPA_MS) return;

  const float medida = medirUltrasonico(PIN_TRIG_TACHO, PIN_ECHO_TACHO);
  if (medida <= 0.0f) {
    if (fallosNivel < 3) ++fallosNivel;
    if (fallosNivel >= 3) {
      distanciaTacho = 0.0f;
      lecturaValida = true;
      porcentaje = 100;
      tachoLleno = true;
      tachoVacio = false;
    }
    return;
  }

  fallosNivel = 0;
  distanciaTacho = medida;
  lecturaValida = true;
  porcentaje = (int)roundf(constrain(
      (DISTANCIA_VACIO - distanciaTacho) * 100.0f /
          (DISTANCIA_VACIO - DISTANCIA_LLENO), 0.0f, 100.0f));
  tachoLleno = distanciaTacho <= DISTANCIA_LLENO;
  tachoVacio = distanciaTacho >= DISTANCIA_VACIO - 1.0f;
}

void medirAcercamiento() {
  distanciaMano = medirUltrasonico(PIN_TRIG_MANO, PIN_ECHO_MANO);
  if (distanciaMano > 0.0f && distanciaMano <= DISTANCIA_APERTURA) {
    ultimaPresencia = millis();
    if (!tapaAbierta) moverTapa(true);
  }
}

void leerGas() {
  gasRaw = digitalRead(PIN_MQ4_DO);

  // El MQ-4 necesita calentar; evitar falsas alarmas al encender.
  if (millis() < GAS_IGNORAR_MS) {
    gasContador = 0;
    gasDetectado = false;
    return;
  }

  const bool detecta = MQ4_ACTIVO_BAJO ? (gasRaw == LOW) : (gasRaw == HIGH);

  if (detecta) {
    if (gasContador < 3) ++gasContador;
  } else {
    if (gasContador > 0) --gasContador;
  }
  gasDetectado = (gasContador >= 3);
}

void escribirLinea(byte fila, const char *texto) {
  pantalla.setCursor(0, fila);
  pantalla.print(texto);
  for (size_t i = strlen(texto); i < 16; ++i) pantalla.print(' ');
}

void actualizarPantalla() {
  char linea[17];
  if (!lecturaValida) {
    escribirLinea(0, "SIN LECTURA");
    snprintf(linea, sizeof(linea), "Ab:%lu %s", contadorAperturas, gasDetectado ? "GAS" : "OK");
    escribirLinea(1, linea);
    return;
  }
  const char *estado = tachoLleno ? "LLENO" : tachoVacio ? "VACIO" : "NIVEL";
  snprintf(linea, sizeof(linea), "%s %3d%% Ab:%lu", estado, porcentaje, contadorAperturas);
  escribirLinea(0, linea);
  snprintf(linea, sizeof(linea), "D:%.1fcm %s", distanciaTacho, gasDetectado ? "GAS" : "OK");
  escribirLinea(1, linea);
}

const uint16_t PATRON_PRUEBA[] = {150, 150};
const uint16_t PATRON_DOBLE[] = {120, 120, 120, 120};
const uint16_t PATRON_INTERMITENTE[] = {180, 320};
const uint16_t PATRON_CUCARACHA[] = {
    150, 100, 150, 100, 150, 300, 150, 100, 150, 100, 150, 300,
    150, 100, 150, 100, 150, 600};
const uint16_t PATRON_RETRO[] = {
    70, 70, 70, 70, 140, 70, 210, 70, 280, 140,
    70, 70, 70, 70, 140, 70, 210, 70, 280, 300};
const uint16_t PATRON_FUNK[] = {
    90, 90, 90, 90, 180, 90, 90, 90, 90, 90,
    180, 90, 90, 90, 90, 90, 180, 180};

const uint16_t *obtenerPatron(PatronSonido p, uint8_t &cantidad, bool &repetir) {
  repetir = false;
  switch (p) {
    case P_PRUEBA:
      cantidad = sizeof(PATRON_PRUEBA) / sizeof(PATRON_PRUEBA[0]);
      return PATRON_PRUEBA;
    case P_DOBLE:
      cantidad = sizeof(PATRON_DOBLE) / sizeof(PATRON_DOBLE[0]);
      return PATRON_DOBLE;
    case P_INTERMITENTE:
      cantidad = sizeof(PATRON_INTERMITENTE) / sizeof(PATRON_INTERMITENTE[0]);
      repetir = true;
      return PATRON_INTERMITENTE;
    case P_CUCARACHA:
      cantidad = sizeof(PATRON_CUCARACHA) / sizeof(PATRON_CUCARACHA[0]);
      return PATRON_CUCARACHA;
    case P_RETRO:
      cantidad = sizeof(PATRON_RETRO) / sizeof(PATRON_RETRO[0]);
      return PATRON_RETRO;
    case P_FUNK:
      cantidad = sizeof(PATRON_FUNK) / sizeof(PATRON_FUNK[0]);
      return PATRON_FUNK;
    default:
      cantidad = 0;
      return nullptr;
  }
}

void buzzerEncender() {
  if (buzzerPasivo) tone(PIN_BUZZER, BUZZER_FRECUENCIA);
  else digitalWrite(PIN_BUZZER, HIGH);
}

void buzzerApagar() {
  noTone(PIN_BUZZER);
  digitalWrite(PIN_BUZZER, LOW);
}

void detenerPatron() {
  patronActual = P_NINGUNO;
  patronRepetir = false;
  patronEsAuto = false;
  pasoPatron = 0;
  buzzerEncendido = false;
  buzzerApagar();
}

void iniciarPatron(PatronSonido p, bool repetir, bool esAuto) {
  patronActual = p;
  patronRepetir = repetir;
  patronEsAuto = esAuto;
  pasoPatron = 0;
  inicioPaso = millis();
  buzzerEncendido = false;
  buzzerApagar();
}

void actualizarBuzzer() {
  const bool alerta = tachoLleno || gasDetectado;
  if (!alerta) silencioAuto = false;

  if (silencioAuto && patronEsAuto) detenerPatron();
  if (!alerta && patronEsAuto) detenerPatron();

  if (patronActual == P_NINGUNO) {
    if (alerta && !silencioAuto) iniciarPatron(P_INTERMITENTE, true, true);
    else {
      buzzerApagar();
      buzzerEncendido = false;
      return;
    }
  }

  if (patronActual == P_CONTINUO) {
    if (!buzzerEncendido) {
      buzzerEncender();
      buzzerEncendido = true;
    }
    return;
  }

  uint8_t cantidad = 0;
  bool repetir = false;
  const uint16_t *pasos = obtenerPatron(patronActual, cantidad, repetir);
  if (!pasos || cantidad == 0) {
    detenerPatron();
    return;
  }

  const unsigned long ahora = millis();
  if (pasoPatron >= cantidad) {
    if (patronRepetir) {
      pasoPatron = 0;
      inicioPaso = ahora;
    } else {
      detenerPatron();
      return;
    }
  }

  const bool encender = (pasoPatron % 2 == 0);
  if (buzzerEncendido != encender) {
    if (encender) buzzerEncender();
    else buzzerApagar();
    buzzerEncendido = encender;
    inicioPaso = ahora;
  }
  if (ahora - inicioPaso >= pasos[pasoPatron]) {
    ++pasoPatron;
    inicioPaso = ahora;
  }
}

void iniciarMdns() {
  if (mdnsIniciado || WiFi.status() != WL_CONNECTED) return;
  if (MDNS.begin(NOMBRE_MDNS)) {
    MDNS.addService("http", "tcp", 80);
    mdnsIniciado = true;
    Serial.printf("mDNS listo: http://%s.local\n", NOMBRE_MDNS);
  }
}

void agregarCors() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
  server.sendHeader("Cache-Control", "no-store");
}

void enviarDatos() {
  String json = "{\"valida\":";
  json += lecturaValida ? "true" : "false";
  json += ",\"distancia\":";
  json += lecturaValida ? String(distanciaTacho, 1) : "null";
  json += ",\"porcentaje\":" + String(porcentaje);
  json += ",\"lleno\":";
  json += tachoLleno ? "true" : "false";
  json += ",\"vacio\":";
  json += tachoVacio ? "true" : "false";
  json += ",\"tapaAbierta\":";
  json += tapaAbierta ? "true" : "false";
  json += ",\"distanciaMano\":";
  json += distanciaMano > 0.0f ? String(distanciaMano, 1) : "null";
  json += ",\"aperturas\":" + String(contadorAperturas);
  json += ",\"gas\":";
  json += gasDetectado ? "true" : "false";
  json += ",\"gasRaw\":" + String(gasRaw);
  json += ",\"alerta\":";
  json += (tachoLleno || gasDetectado) ? "true" : "false";
  json += ",\"silencio\":";
  json += silencioAuto ? "true" : "false";
  json += ",\"rssi\":" + String(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0);
  json += ",\"uptime\":" + String(millis() / 1000UL);
  json += ",\"ip\":\"";
  json += WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "0.0.0.0";
  json += "\",\"ssid\":\"";
  json += WiFi.status() == WL_CONNECTED ? WiFi.SSID() : NOMBRE_WIFI;
  json += "\"}";
  agregarCors();
  server.send(200, "application/json", json);
}

void manejarSonido() {
  const String p = server.arg("p");
  const String modo = server.arg("modo");
  PatronSonido patron = P_NINGUNO;
  bool repetir = false;

  if (modo == "activo" || modo == "pasivo") {
    buzzerPasivo = (modo == "pasivo");
    preferencias.putBool("bzPasivo", buzzerPasivo);
  }

  if (p == "prueba") {
    patron = P_PRUEBA;
  } else if (p == "doble") {
    patron = P_DOBLE;
  } else if (p == "intermitente") {
    patron = P_INTERMITENTE;
    repetir = true;
  } else if (p == "continuo") {
    patron = P_CONTINUO;
    repetir = true;
  } else if (p == "cucaracha") {
    patron = P_CUCARACHA;
  } else if (p == "retro") {
    patron = P_RETRO;
  } else if (p == "funk") {
    patron = P_FUNK;
  } else if (p == "silencio") {
    silencioAuto = (tachoLleno || gasDetectado);
    detenerPatron();
  } else {
    agregarCors();
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"patron desconocido\"}");
    return;
  }

  if (patron != P_NINGUNO) iniciarPatron(patron, repetir, false);

  String json = "{\"ok\":true,\"patron\":\"";
  json += p;
  json += "\",\"modo\":\"";
  json += buzzerPasivo ? "pasivo" : "activo";
  json += "\",\"silencio\":";
  json += silencioAuto ? "true" : "false";
  json += "}";
  agregarCors();
  server.send(200, "application/json", json);
}

void setup() {
  Serial.begin(115200);

  preferencias.begin("basurero", false);
  contadorAperturas = preferencias.getULong("abiertas", 0);
  buzzerPasivo = preferencias.getBool("bzPasivo", true);

  pinMode(PIN_TRIG_TACHO, OUTPUT);
  pinMode(PIN_ECHO_TACHO, INPUT);
  pinMode(PIN_TRIG_MANO, OUTPUT);
  pinMode(PIN_ECHO_MANO, INPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_MQ4_DO, INPUT);
  digitalWrite(PIN_TRIG_TACHO, LOW);
  digitalWrite(PIN_TRIG_MANO, LOW);

  Wire.begin(PIN_SDA_LCD, PIN_SCL_LCD);
  pantalla.init();
  pantalla.backlight();
  pantalla.clear();
  escribirLinea(0, "Bote de basura");
  escribirLinea(1, "Iniciando...");

  servoTapa.setPeriodHertz(50);
  servoTapa.attach(PIN_SERVO, 500, 2500);
  moverTapa(false);
  ultimaPresencia = millis();

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(NOMBRE_WIFI, CLAVE_WIFI);

  escribirLinea(0, "Conectando WiFi");
  escribirLinea(1, NOMBRE_WIFI);
  Serial.printf("Conectando a WiFi: %s\n", NOMBRE_WIFI);
  const unsigned long inicioWifi = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicioWifi < 15000UL) {
    delay(250);
    Serial.print('.');
  }
  Serial.println();

  server.on("/", HTTP_GET, []() {
    agregarCors();
    server.send_P(200, "text/html; charset=utf-8", PAGINA);
  });
  server.on("/datos", HTTP_GET, enviarDatos);
  server.on("/datos", HTTP_OPTIONS, []() {
    agregarCors();
    server.send(204);
  });
  server.on("/sonido", HTTP_GET, manejarSonido);
  server.on("/sonido", HTTP_OPTIONS, []() {
    agregarCors();
    server.send(204);
  });
  server.begin();

  if (WiFi.status() == WL_CONNECTED) {
    iniciarMdns();
    Serial.printf("WiFi conectado: %s\n", WiFi.SSID());
    Serial.print("IP: ");
    Serial.println(WiFi.localIP());
    Serial.printf("Datos: http://%s/datos  o  http://%s.local/datos\n",
                  WiFi.localIP().toString().c_str(), NOMBRE_MDNS);
    escribirLinea(0, "WiFi OK");
    escribirLinea(1, WiFi.localIP().toString().c_str());
  } else {
    Serial.println("WiFi sin conexion; se reintentara en segundo plano");
    escribirLinea(0, "WiFi sin conexion");
    escribirLinea(1, "Reintentando...");
  }
  Serial.printf("Aperturas guardadas: %lu\n", contadorAperturas);
  Serial.println("LCD SDA=23 SCL=19; buzzer=14; servo=4; tacho=25/26; mano=27/18; MQ-4=13");
}

void loop() {
  server.handleClient();
  const unsigned long ahora = millis();

  if (WiFi.status() != WL_CONNECTED) {
    if (ahora - ultimoIntentoWifi >= 10000UL) {
      ultimoIntentoWifi = ahora;
      WiFi.reconnect();
      if (!wifiAvisada) {
        wifiAvisada = true;
        Serial.println("WiFi desconectado; reintentando...");
      }
    }
  } else if (wifiAvisada) {
    wifiAvisada = false;
    iniciarMdns();
    Serial.printf("WiFi reconectado. IP: %s\n", WiFi.localIP().toString().c_str());
    escribirLinea(0, "WiFi OK");
    escribirLinea(1, WiFi.localIP().toString().c_str());
  }

  if (ahora - ultimaGas >= 200UL) {
    ultimaGas = ahora;
    leerGas();
  }

  if (ahora - ultimaMedicion >= 150UL) {
    ultimaMedicion = ahora;
    if (turnoMano) medirAcercamiento();
    else medirNivelTacho();
    turnoMano = !turnoMano;
    if (!turnoMano) {
      actualizarPantalla();
      digitalWrite(PIN_LED, tachoVacio ? HIGH : LOW);
      Serial.printf("Tacho: %.1f cm | %d%% | %s | tapa %s | Abr:%lu | Gas:%s\n",
                    distanciaTacho, porcentaje,
                    !lecturaValida ? "SIN LECTURA" : tachoLleno ? "LLENO" : tachoVacio ? "VACIO" : "DISPONIBLE",
                    tapaAbierta ? "ABIERTA" : "CERRADA",
                    contadorAperturas, gasDetectado ? "ALERTA" : "OK");
    }
  }
  if (tapaAbierta && millis() - ultimaPresencia >= RETARDO_CIERRE) moverTapa(false);
  actualizarBuzzer();
}
