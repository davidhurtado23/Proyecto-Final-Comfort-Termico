/** @file ConfortTermico.ino
 * @brief Control de acceso y confort termico - Arduino Mega 2560.
 * Tareas cooperativas con AsyncTaskLib y StateMachineLib (Luis Llamas).
 * Modo fisico: DHT11, Hall KY-024, buzzer activo HW-512.
 * Ventilacion por rele segun PMV; acceso indicado por LED y buzzer.
 * No se utilizan esperas delay() en el codigo propio.
 * @note Temperatura radiante y velocidad del aire estimadas.
 * @see https://www.ergonautas.upv.es/metodos/fanger/fanger-ayuda.php
 */
#include <Arduino.h>
#include <LiquidCrystal.h>
#include <Keypad.h>
#include <SPI.h>
#include <MFRC522.h>
#include <EEPROM.h>
#include <DHT.h>
#include "StateMachineLib.h"
#include "AsyncTaskLib.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

// CONFIGURACION
#define MODO_WOKWI 0
#define USAR_HALL_PUERTA 1   // 0: prueba; 1: puerta real.
#define RESTABLECER_CLAVES 0  // Usar una vez y luego cambiar a 0.
#define MODO_ALTA 0          // 1: permite reemplazar tarjetas por Serial.
#define BUZZER_ACTIVO 1      // HW-512; 0 si se utiliza un buzzer pasivo.
//definir pines
#define LED_R 26
#define LED_G 24
#define LED_B 25
#define BUZZER 8
#define RELE 9
#define DHT_PIN 7
#define RFID_SS 53
#define RFID_RST 47
#define PIN_NTC A0
#define PIN_LDR A1
#define PIN_HALL A2
//Niveles electricos
const byte LED_ON = HIGH;
const byte LED_OFF = LOW;
const byte RELE_ON = HIGH; // Rele activo alto; verificar con COM y NO.
const byte RELE_OFF = LOW;
//PARAMETROS DE LOS SENSORES
// Solo se usan para detectar puerta cuando USAR_HALL_PUERTA = 1.
// Calibrar con iman y sin iman antes de activar ese modo.
const int HALL_CERRADO = 630;
const int HALL_ABIERTO = 600;
const bool HALL_CERRADO_ALTO = true;

const bool NTC_A_GND = true;
//Calcular la temperatura (resistencia del termisor)
const float NTC_BETA = 3950.0; //coeficiente beta
const float NTC_R25 = 10000.0; //resistecia nominal 25 
const float NTC_RSERIE = 10000.0;  
//Periodos de lectura
const unsigned long PERIODO_DHT = 3000UL;
const unsigned long VIGENCIA_DHT = 6000UL;
const float PMV_LIMITE = 0.5;
// Parametros de confort, cuando activar y desactivar la ventilacion
const float PMV_APAGAR = 0.3;
const float V_APAGADO = 0.10;
const float V_ENCENDIDO = 0.35;
const unsigned long BLOQUEO = 30000UL;
const unsigned long AUTORIZACION = 5000UL;
const unsigned long LIMITE_PUERTA = 10000UL;
const unsigned long LIMITE_CLAVE = 30000UL;
const unsigned long MIN_RELE = 10000UL;
const byte N_USUARIOS = 3;
const byte MAX_USOS = 4;
const byte MAX_INTENTOS = 3;

LiquidCrystal lcd(12, 11, 5, 4, 3, 2);

char teclas[4][4] = {
  {'1','2','3','A'},
  {'4','5','6','B'},
  {'7','8','9','C'},
  {'*','0','#','D'}
};
byte filas[4] = {36,38,40,42};
byte columnas[4] = {44,46,48,49};
Keypad teclado(makeKeymap(teclas), filas, columnas, 4, 4); //Permite leer las teclas
MFRC522 rfid(RFID_SS, RFID_RST); //permite leer el UID de las tarjetas y comprobar si están registradas.
#if MODO_WOKWI
DHT dht(DHT_PIN, DHT22);
#else
DHT dht(DHT_PIN, DHT11);
#endif
//ESTRUCTURA DE DATOS 
// USUARIOS Y EEPROM: misma estructura y firma del programa anterior.
/** @brief Perfil persistente identificado por UID y clave individual. */
struct Usuario {
  byte longitudUid;
  byte uid[10];
  char nombre[12];
  char clave[5];
  byte usos;
  uint16_t desde;
  uint16_t hasta;
  float met;
  float clo;
};
/** @brief Firma de formato y tres perfiles almacenados en EEPROM. */
struct Datos {
  uint32_t firma;
  Usuario usuarios[N_USUARIOS];
};
Datos datos;
const uint32_t FIRMA = 0x43544612UL + MODO_WOKWI; //Formato esperado
bool guardarPendiente = false;
int8_t alta = -1;
int8_t candidato = -1;
//Variables de control de usuario
bool presentes[N_USUARIOS] = {false,false,false};
byte cantidad = 0;
unsigned long horaTarjeta = 0;
unsigned long horaIngreso[N_USUARIOS] = {86400UL,86400UL,86400UL};
int8_t ultimoIngreso = -1;
char clave[5] = "";
char nueva[5] = "";
byte digitos = 0;
byte intentos = 0;
//Maquina de estados
/** @brief Estados de la FSM de acceso. */
enum Estado {
  ESTADO_IDLE, ESTADO_CLAVE, ESTADO_CAMBIO, ESTADO_CONFIRMAR,
  ESTADO_OPEN, ESTADO_PUERTA, ESTADO_ERR, ESTADO_ALR
};
//Eventos de la maquina
/** @brief Eventos de autenticacion y seguridad. */
enum Evento {
  NINGUNO, TARJETA, FALLA, CORRECTA, RENOVAR, NUEVA,
  CAMBIADA, CANCELAR, INTRUSION
};
/** @brief Clasificacion del confort ambiental. */
enum Clima { SIN_PERSONAS, SIN_DATOS, FRIO, CONFORT, CALOR };
enum Sonido { SILENCIO, GERENTE, COORDINADOR, OPERARIO, ERROR_SON, ALARMA };

StateMachine stateMachine(8, 24); //Creacion de la maquina de estados 
StateMachine climaMachine(5, 20); //Creacion de la mquina del confort termico
Estado estadoActual = ESTADO_IDLE;
Evento input = NINGUNO;
Clima estadoClima = SIN_PERSONAS; //Estado en el que realmente se encuntra en la maquina 
Clima climaDeseado = SIN_PERSONAS; //Almacena el estado al que se desea cambiar.
unsigned long tiempoEstado = 0;
unsigned long tiempoRele = 0;
bool puertaCerrada = true;
bool hallListo = false;
bool hallCandidato = true;
byte hallEstables = 0;
int hall = 0;
int luz = 0;
float temperatura = NAN;
float humedad = NAN;
float ntc = NAN;
float pmv = NAN;
float ppd = NAN;
bool ambienteValido = false;
bool dhtIntentado = false;
bool errorCalculoPMV = false;
bool pmvValido = false;
bool ventilador = false;
bool solicitudVentilador = false;
unsigned long ultimaMedida = 0;
byte paginaLCD = 0;
unsigned long tiempoPagina = 0;
bool pedirTarjeta = false;

Sonido pedido = SILENCIO;
Sonido sonidoActual = SILENCIO;
byte faseSonido = 0;
unsigned long tiempoSonido = 0;
// Duraciones alternadas de sonido y silencio (ms).
const unsigned int patrones[5][6] = {
  {120,0,0,0,0,0},
  {70,80,70,0,0,0},
  {70,80,70,80,70,0},
  {40,40,40,40,40,0},
  {100,300,100,300,100,0}
};
const byte pasos[5] = {1,3,5,5,5};

unsigned long relojAnterior = 0;
unsigned long restoMs = 0;
uint16_t minutoDia = 480;
bool horaValida = MODO_WOKWI;
char comando[16] = "";
byte largoComando = 0;
bool comandoLargo = false;

// PROTOTIPOS DE TAREAS
void prepararEstado(Estado estado);
void tareaHall();
void tareaRFID();
void tareaTeclado();
void tareaMaquina();
void tareaDHT();
void tareaAnalogicos();
void tareaConfort();
void tareaVentilador();
void tareaIndicadores();
void tareaSonido();
void tareaLCD();
void tareaReloj();
void tareaEEPROM();

AsyncTask tHall(20,true,tareaHall); // Detectar estado de la puerta 
AsyncTask tRFID(100,true,tareaRFID); //leer tarjetas
AsyncTask tTeclado(50,true,tareaTeclado); //leer teclado
AsyncTask tMaquina(10,true,tareaMaquina); //Actualizar maquina de estados
AsyncTask tDHT(PERIODO_DHT,true,tareaDHT); // leer temperatura y humedad
AsyncTask tAnalogicos(500,true,tareaAnalogicos); // Leer NCT y LDR
AsyncTask tConfort(2000,true,tareaConfort); // Calcular PMV y PPD 
AsyncTask tVentilador(100,true,tareaVentilador); //Controlar rele 
AsyncTask tIndicadores(20,true,tareaIndicadores); //Controlar LED
AsyncTask tSonido(20,true,tareaSonido); //Controlar buzzer
AsyncTask tLCD(250,true,tareaLCD); //Acutualizar pantalla 
AsyncTask tReloj(50,true,tareaReloj); // Actualizar reloj y serial
AsyncTask tEEPROM(5,true,tareaEEPROM);// Guardar informacion

// INICIALIZACION Y REGISTRO
/** @brief Recupera usuarios de EEPROM o inicializa los perfiles predeterminados. */
void cargarUsuarios() {
  EEPROM.get(0, datos);
  bool valido = datos.firma == FIRMA;

  for (byte i = 0; i < N_USUARIOS && valido; i++) {
    Usuario &u = datos.usuarios[i];
    if (u.longitudUid > 10 || u.clave[4] != 0 ||
        u.nombre[11] != 0 || u.desde >= 1440 || u.hasta >= 1440 ||
        !isfinite(u.met) || !isfinite(u.clo) ||
        u.met < 0.8 || u.met > 4 || u.clo < 0 || u.clo > 2) {
      valido = false;
    }
    for (byte j = 0; j < 4 && valido; j++) {
      if (u.clave[j] < '0' || u.clave[j] > '9') {
        valido = false;
      }
    }
  }
  if (valido) {
    return;
  }

  memset(&datos, 0, sizeof(datos));
  datos.firma = FIRMA;
  const char* nombres[] = {"GERENTE","COORDINADOR","OPERARIO"};
  const char* claves[] = {"1234","5678","9012"};
  const float mets[] = {1.2,1.6,2.0};
  const float clos[] = {1.0,0.7,0.6};
  const uint16_t desde[] = {420,480,360};
  const uint16_t hasta[] = {1200,1080,1020};
  for (byte i = 0; i < N_USUARIOS; i++) {
    Usuario &u = datos.usuarios[i];
    strcpy(u.nombre,nombres[i]);
    strcpy(u.clave,claves[i]);
    u.met = mets[i];
    u.clo = clos[i];
    u.desde = desde[i];
    u.hasta = hasta[i];
  }
#if MODO_WOKWI
  const byte uidDemo[3][4] = {{1,2,3,4},{0x11,0x22,0x33,0x44},{0x55,0x66,0x77,0x88}};
  for (byte i = 0; i < N_USUARIOS; i++) {
    datos.usuarios[i].longitudUid = 4;
    memcpy(datos.usuarios[i].uid,uidDemo[i],4);
  }
#endif
  guardarPendiente = true;
}

/** @brief Escribe una copia pendiente de datos, un byte por ejecucion. */
void tareaEEPROM() {
  static Datos copia;
  static bool escribiendo = false;
  static unsigned int indice = 0;
  if (!escribiendo) {
    if (!guardarPendiente) {
      return;
    }
    copia = datos;
    guardarPendiente = false;
    escribiendo = true;
    indice = 0;
  }
  const byte* bytes = (const byte*)&copia;
  unsigned int pos = (indice + sizeof(copia.firma)) % sizeof(Datos);
  EEPROM.update(pos, bytes[pos]);
  indice++;
  if (indice >= sizeof(Datos)) {
    escribiendo = false;
    Serial.println("EEPROM: datos guardados");
  }
}

/** @brief Comprueba la franja horaria; permite la salida de usuarios presentes. */
bool horarioPermitido(byte i) {
  if (presentes[i]) {
    return true;
  }
  if (!horaValida) {
    return false;
  }
  uint16_t desde = datos.usuarios[i].desde;
  uint16_t hasta = datos.usuarios[i].hasta;
  if (desde < hasta) {
    return minutoDia >= desde && minutoDia < hasta;
  }
  return minutoDia >= desde || minutoDia < hasta;
}

/** @brief Convierte segundos del dia a una cadena HH:MM:SS. */
void imprimirHora(unsigned long hora, char* salida, size_t n) {
  snprintf(salida,n,"%02lu:%02lu:%02lu",
           hora / 3600UL,(hora / 60UL) % 60UL,hora % 60UL);
}

// TAREA: RELOJ Y COMANDOS SERIAL
/** @brief Procesa comandos de reloj y registro de tarjetas por Serial. */
void procesarComando() {
  if (largoComando == 5 && comando[0] == 'T') {
    bool valido = true;
    for (byte i = 1; i < 5; i++) {
      if (comando[i] < '0' || comando[i] > '9') {
        valido = false;
      }
    }
    int h = (comando[1]-'0')*10 + comando[2]-'0';
    int m = (comando[3]-'0')*10 + comando[4]-'0';
    if (valido && h >= 0 && h < 24 && m >= 0 && m < 60) {
      minutoDia = h*60+m;
      restoMs = 0;
      relojAnterior = millis();
      horaValida = true;
      Serial.println("Hora configurada");
      return;
    }
  }
  if (largoComando == 2 && comando[0] == 'R' &&
      comando[1] >= '1' && comando[1] <= '3') {
    byte i = comando[1]-'1';
    if (estadoActual != ESTADO_IDLE) {
      Serial.println("Espere estado IDLE");
    } else if (datos.usuarios[i].longitudUid && !MODO_ALTA) {
      Serial.println("Ya registrada. MODO_ALTA=1 para reemplazar.");
    } else if (presentes[i]) {
      Serial.println("Usuario presente; no se puede reemplazar");
    } else {
      alta = i;
      Serial.print("Acerque tarjeta de ");
      Serial.println(datos.usuarios[i].nombre);
    }
    return;
  }
  if (strcmp(comando,"X") == 0) {
    alta = -1;
    Serial.println("Registro cancelado");
    return;
  }
  if (strcmp(comando,"L") == 0) {
    for (byte i = 0; i < N_USUARIOS; i++) {
      Serial.print(datos.usuarios[i].nombre);
      Serial.print(": ");
      if (datos.usuarios[i].longitudUid) {
        Serial.println("registrado");
      } else {
        Serial.println("sin tarjeta");
      }
    }
    return;
  }
  Serial.println("Comandos: T HHMM sin espacio (T0800), R1 R2 R3, X, L");
}

/** @brief Actualiza el reloj mediante millis y recibe comandos acotados. */
void tareaReloj() {
  unsigned long ahora = millis();
  unsigned long diferencia = ahora - relojAnterior;
  relojAnterior = ahora;
  if (horaValida) {
    restoMs += diferencia;
    minutoDia = (minutoDia + restoMs / 60000UL) % 1440;
    restoMs %= 60000UL;
  }
  // Limitar lectura por ejecucion para no monopolizar el loop.
  for (byte i = 0; i < 16 && Serial.available(); i++) {
    char c = Serial.read();
    if (c == '\r' || c == '\n') {
      if (largoComando && !comandoLargo) {
        comando[largoComando] = 0;
        procesarComando();
      }
      largoComando = 0;
      comandoLargo = false;
    } else if (largoComando < sizeof(comando)-1) {
      comando[largoComando++] = c;
    } else {
      comandoLargo = true;
    }
  }
}

// TAREA: HALL. Sin iman se lee A2, pero no se inventa una deteccion.
/** @brief Lee el Hall analogico y confirma cambios con histeresis y tres muestras. */
void tareaHall() {
  hall = analogRead(PIN_HALL);
  if (!USAR_HALL_PUERTA) {
    puertaCerrada = true;
    hallListo = true;
    return;
  }
  int valor = HALL_CERRADO_ALTO ? hall : 1023-hall;
  bool lectura = hallCandidato;
  if (valor >= HALL_CERRADO) {
    lectura = true;
  } else if (valor <= HALL_ABIERTO) {
    lectura = false;
  } else if (!hallListo) {
    hallEstables = 0;
    return;
  }
  if (lectura != hallCandidato) {
    hallCandidato = lectura;
    hallEstables = 1;
  } else if (hallEstables < 3) {
    hallEstables++;
  }
  if (hallEstables >= 3) {
    puertaCerrada = hallCandidato;
    hallListo = true;
  }
}

// TAREA: RFID
/** @brief Lee el UID, registra tarjetas o inicia autenticacion del usuario. */
void tareaRFID() {
  if (estadoActual != ESTADO_IDLE || input != NINGUNO) {
    return;
  }
  if (alta < 0 && (!hallListo || !puertaCerrada || !horaValida)) {
    return;
  }
  if (!rfid.PICC_IsNewCardPresent() || !rfid.PICC_ReadCardSerial()) {
    return;
  }
  byte longitud = rfid.uid.size;
  int8_t encontrado = -1;
  if (longitud && longitud <= 10) {
    for (byte i = 0; i < N_USUARIOS; i++) {
      if (datos.usuarios[i].longitudUid == longitud &&
          memcmp(datos.usuarios[i].uid,rfid.uid.uidByte,longitud) == 0) {
        encontrado = i;
        break;
      }
    }
    if (alta >= 0) {
      if (encontrado < 0 || encontrado == alta) {
        Usuario &u = datos.usuarios[alta];
        memset(u.uid,0,10);
        memcpy(u.uid,rfid.uid.uidByte,longitud);
        u.longitudUid = longitud;
        guardarPendiente = true;
        Serial.print("Registrado: ");
        Serial.println(u.nombre);
        alta = -1;
      } else {
        Serial.println("Tarjeta ya asignada a otro usuario");
      }
    } else if (encontrado >= 0 && horarioPermitido(encontrado)) {
      candidato = encontrado;
      horaTarjeta = (unsigned long)minutoDia*60UL + restoMs/1000UL;
      input = TARJETA;
      Serial.print("RFID reconocido: ");
      Serial.println(datos.usuarios[candidato].nombre);
    } else {
      intentos++;
      input = FALLA;
      Serial.println(encontrado < 0 ? "Tarjeta no registrada" : "Fuera de horario");
    }
  }
  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();
}

// TAREA: TECLADO
/** @brief Lee el teclado, navega por pantallas y valida o renueva el PIN. */
void tareaTeclado() {
  char tecla = teclado.getKey();
  if (!tecla || input != NINGUNO || alta >= 0) {
    return;
  }
  if (estadoActual == ESTADO_IDLE) {
    if (tecla == 'A') {
      // A muestra primero el PMV; luego permite consultar los sensores.
      if (paginaLCD == 3) {
        paginaLCD = 1;
      } else if (paginaLCD == 1) {
        paginaLCD = 2;
      } else {
        paginaLCD = 3;
      }
    } else if (tecla == 'B') {
      paginaLCD = 0;
      pedirTarjeta = false;
    } else if (tecla == 'C') {
      paginaLCD = 4;
    } else {
      paginaLCD = 0;
      pedirTarjeta = true;
    }
    tiempoPagina = millis();
    return;
  }
  if (candidato < 0 ||
      (estadoActual != ESTADO_CLAVE && estadoActual != ESTADO_CAMBIO &&
       estadoActual != ESTADO_CONFIRMAR)) {
    return;
  }
  if (tecla == 'D') {
    input = CANCELAR;
    return;
  }
  if (tecla == '*') {
    digitos = 0;
    clave[0] = 0;
    return;
  }
  if (tecla >= '0' && tecla <= '9' && digitos < 4) {
    clave[digitos++] = tecla;
    clave[digitos] = 0;
    return;
  }
  if (tecla != '#') {
    return;
  }
  if (!horarioPermitido(candidato)) {
    intentos++;
    input = FALLA;
    return;
  }
  Usuario &u = datos.usuarios[candidato];
  if (estadoActual == ESTADO_CLAVE) {
    if (digitos != 4 || strcmp(clave,u.clave)) {
      intentos++;
      input = FALLA;
    } else if (u.usos >= MAX_USOS) {
      input = RENOVAR;
    } else {
      input = CORRECTA;
    }
  } else if (estadoActual == ESTADO_CAMBIO) {
    bool distinta = digitos == 4;
    for (byte i = 0; i < N_USUARIOS; i++) {
      if (!strcmp(clave,datos.usuarios[i].clave)) {
        distinta = false;
      }
    }
    if (distinta) {
      strcpy(nueva,clave);
      input = NUEVA;
    }
  } else if (digitos == 4 && !strcmp(clave,nueva)) {
    strcpy(u.clave,nueva);
    u.usos = 0;
    guardarPendiente = true;
    input = CAMBIADA;
  }
  if (input == NINGUNO) {
    intentos++;
    input = FALLA;
  }
}

// ACCIONES DE LA MAQUINA DE ESTADOS
/** @brief Inicializa temporizacion y entrada de clave al cambiar de estado. */
void prepararEstado(Estado estado) {
  estadoActual = estado;
  tiempoEstado = millis();
  digitos = 0;
  clave[0] = 0;
}

/** @brief Actualiza ocupacion, hora de ingreso y contador de usos; solicita persistencia. */
void confirmarPaso() {
  if (candidato < 0) {
    return;
  }
  Usuario &u = datos.usuarios[candidato];
  presentes[candidato] = !presentes[candidato];
  if (u.usos < MAX_USOS) {
    u.usos++;
  }
  guardarPendiente = true;
  if (presentes[candidato]) {
    cantidad++;
    ultimoIngreso = candidato;
    horaIngreso[candidato] = horaTarjeta;
    char hora[12];
    imprimirHora(horaTarjeta,hora,sizeof(hora));
    Serial.print("INGRESO ");
    Serial.print(u.nombre);
    Serial.print(" ");
    Serial.println(hora);
  } else {
    cantidad--;
    Serial.print("SALIDA ");
    Serial.println(u.nombre);
  }
  pmvValido = false;
  solicitudVentilador = false;
  climaDeseado = cantidad ? SIN_DATOS : SIN_PERSONAS;
}

/** @brief Restablece la autenticacion y selecciona la pantalla de reposo. */
void entrarIdle() {
  prepararEstado(ESTADO_IDLE);
  candidato = -1;
  nueva[0] = 0;
  pedirTarjeta = false;
  // Al terminar un acceso, mostrar el confort si hay ocupantes.
  paginaLCD = cantidad > 0 ? 3 : 0;
}
/** @brief Prepara la solicitud de clave. */
void entrarClave() {
  prepararEstado(ESTADO_CLAVE);
}
/** @brief Prepara la solicitud de una clave nueva. */
void entrarCambio() {
  prepararEstado(ESTADO_CAMBIO);
}
/** @brief Prepara la confirmacion de la clave nueva. */
void entrarConfirmar() {
  prepararEstado(ESTADO_CONFIRMAR);
}
/** @brief Inicia la autorizacion temporal y el sonido del perfil. */
void entrarOpen() {
  prepararEstado(ESTADO_OPEN);
  intentos = 0;
  nueva[0] = 0;
  pedido = (Sonido)(GERENTE + candidato);
  if (!USAR_HALL_PUERTA) {
    confirmarPaso();
  }
  Serial.println("OPEN: acceso autorizado");
}
/** @brief Inicia la espera de cierre tras apertura autorizada. */
void entrarPuerta() {
  prepararEstado(ESTADO_PUERTA);
}
/** @brief Registra el estado de acceso denegado y solicita sonido de error. */
void entrarError() {
  prepararEstado(ESTADO_ERR);
  candidato = -1;
  pedido = ERROR_SON;
  Serial.println("ERR: acceso denegado");
}
/** @brief Inicia el bloqueo temporal y cancela el registro de tarjeta. */
void entrarAlarma() {
  prepararEstado(ESTADO_ALR);
  candidato = -1;
  alta = -1;
  pedido = ALARMA;
  Serial.println("ALR: bloqueo temporal");
}
//Configuracion de la transiciones
/** @brief Define estados, transiciones y acciones del control de acceso. */
void configurarMaquina() {
  stateMachine.AddTransition(ESTADO_IDLE,ESTADO_ALR,[](){
    return input == INTRUSION || (input == FALLA && intentos >= MAX_INTENTOS);
  });
  stateMachine.AddTransition(ESTADO_IDLE,ESTADO_CLAVE,[](){return input == TARJETA;});
  stateMachine.AddTransition(ESTADO_IDLE,ESTADO_ERR,[](){return input == FALLA;});

  stateMachine.AddTransition(ESTADO_CLAVE,ESTADO_ALR,[](){
    return input == INTRUSION || (input == FALLA && intentos >= MAX_INTENTOS);
  });
  stateMachine.AddTransition(ESTADO_CLAVE,ESTADO_ERR,[](){return input == FALLA;});
  stateMachine.AddTransition(ESTADO_CLAVE,ESTADO_CAMBIO,[](){return input == RENOVAR;});
  stateMachine.AddTransition(ESTADO_CLAVE,ESTADO_OPEN,[](){return input == CORRECTA;});
  stateMachine.AddTransition(ESTADO_CLAVE,ESTADO_IDLE,[](){
    return input == CANCELAR || millis()-tiempoEstado >= LIMITE_CLAVE;
  });

  stateMachine.AddTransition(ESTADO_CAMBIO,ESTADO_ALR,[](){
    return input == INTRUSION || (input == FALLA && intentos >= MAX_INTENTOS);
  });
  stateMachine.AddTransition(ESTADO_CAMBIO,ESTADO_ERR,[](){return input == FALLA;});
  stateMachine.AddTransition(ESTADO_CAMBIO,ESTADO_CONFIRMAR,[](){return input == NUEVA;});
  stateMachine.AddTransition(ESTADO_CAMBIO,ESTADO_IDLE,[](){
    return input == CANCELAR || millis()-tiempoEstado >= LIMITE_CLAVE;
  });

  stateMachine.AddTransition(ESTADO_CONFIRMAR,ESTADO_ALR,[](){
    return input == INTRUSION || (input == FALLA && intentos >= MAX_INTENTOS);
  });
  stateMachine.AddTransition(ESTADO_CONFIRMAR,ESTADO_ERR,[](){return input == FALLA;});
  stateMachine.AddTransition(ESTADO_CONFIRMAR,ESTADO_OPEN,[](){return input == CAMBIADA;});
  stateMachine.AddTransition(ESTADO_CONFIRMAR,ESTADO_IDLE,[](){
    return input == CANCELAR || millis()-tiempoEstado >= LIMITE_CLAVE;
  });

  stateMachine.AddTransition(ESTADO_OPEN,ESTADO_PUERTA,[](){
    return USAR_HALL_PUERTA && !puertaCerrada && millis()-tiempoEstado < AUTORIZACION;
  });
  stateMachine.AddTransition(ESTADO_OPEN,ESTADO_ALR,[](){
    return USAR_HALL_PUERTA && !puertaCerrada && millis()-tiempoEstado >= AUTORIZACION;
  });
  stateMachine.AddTransition(ESTADO_OPEN,ESTADO_IDLE,[](){
    return millis()-tiempoEstado >= AUTORIZACION;
  });

  stateMachine.AddTransition(ESTADO_PUERTA,ESTADO_ALR,[](){
    return !puertaCerrada && millis()-tiempoEstado >= LIMITE_PUERTA;
  });
  stateMachine.AddTransition(ESTADO_PUERTA,ESTADO_IDLE,[](){return puertaCerrada;});

  stateMachine.AddTransition(ESTADO_ERR,ESTADO_ALR,[](){return input == INTRUSION;});
  stateMachine.AddTransition(ESTADO_ERR,ESTADO_IDLE,[](){return millis()-tiempoEstado >= 1200UL;});
  stateMachine.AddTransition(ESTADO_ALR,ESTADO_IDLE,[](){
    return millis()-tiempoEstado >= BLOQUEO && (!USAR_HALL_PUERTA || puertaCerrada);
  });

  stateMachine.SetOnEntering(ESTADO_IDLE,entrarIdle);
  stateMachine.SetOnEntering(ESTADO_CLAVE,entrarClave);
  stateMachine.SetOnEntering(ESTADO_CAMBIO,entrarCambio);
  stateMachine.SetOnEntering(ESTADO_CONFIRMAR,entrarConfirmar);
  stateMachine.SetOnEntering(ESTADO_OPEN,entrarOpen);
  stateMachine.SetOnEntering(ESTADO_PUERTA,entrarPuerta);
  stateMachine.SetOnEntering(ESTADO_ERR,entrarError);
  stateMachine.SetOnEntering(ESTADO_ALR,entrarAlarma);
  stateMachine.SetState(ESTADO_IDLE, false, true);
}

/** @brief Define las transiciones entre los cinco estados termicos. */
void configurarMaquinaClima() {
  climaMachine.AddTransition(SIN_PERSONAS,SIN_DATOS,[](){return climaDeseado == SIN_DATOS;});
  climaMachine.AddTransition(SIN_PERSONAS,FRIO,[](){return climaDeseado == FRIO;});
  climaMachine.AddTransition(SIN_PERSONAS,CONFORT,[](){return climaDeseado == CONFORT;});
  climaMachine.AddTransition(SIN_PERSONAS,CALOR,[](){return climaDeseado == CALOR;});
  climaMachine.AddTransition(SIN_DATOS,SIN_PERSONAS,[](){return climaDeseado == SIN_PERSONAS;});
  climaMachine.AddTransition(SIN_DATOS,FRIO,[](){return climaDeseado == FRIO;});
  climaMachine.AddTransition(SIN_DATOS,CONFORT,[](){return climaDeseado == CONFORT;});
  climaMachine.AddTransition(SIN_DATOS,CALOR,[](){return climaDeseado == CALOR;});
  climaMachine.AddTransition(FRIO,SIN_PERSONAS,[](){return climaDeseado == SIN_PERSONAS;});
  climaMachine.AddTransition(FRIO,SIN_DATOS,[](){return climaDeseado == SIN_DATOS;});
  climaMachine.AddTransition(FRIO,CONFORT,[](){return climaDeseado == CONFORT;});
  climaMachine.AddTransition(FRIO,CALOR,[](){return climaDeseado == CALOR;});
  climaMachine.AddTransition(CONFORT,SIN_PERSONAS,[](){return climaDeseado == SIN_PERSONAS;});
  climaMachine.AddTransition(CONFORT,SIN_DATOS,[](){return climaDeseado == SIN_DATOS;});
  climaMachine.AddTransition(CONFORT,FRIO,[](){return climaDeseado == FRIO;});
  climaMachine.AddTransition(CONFORT,CALOR,[](){return climaDeseado == CALOR;});
  climaMachine.AddTransition(CALOR,SIN_PERSONAS,[](){return climaDeseado == SIN_PERSONAS;});
  climaMachine.AddTransition(CALOR,SIN_DATOS,[](){return climaDeseado == SIN_DATOS;});
  climaMachine.AddTransition(CALOR,FRIO,[](){return climaDeseado == FRIO;});
  climaMachine.AddTransition(CALOR,CONFORT,[](){return climaDeseado == CONFORT;});
  climaMachine.SetOnEntering(SIN_PERSONAS,[](){estadoClima = SIN_PERSONAS;});
  climaMachine.SetOnEntering(SIN_DATOS,[](){estadoClima = SIN_DATOS;});
  climaMachine.SetOnEntering(FRIO,[](){estadoClima = FRIO;});
  climaMachine.SetOnEntering(CONFORT,[](){estadoClima = CONFORT;});
  climaMachine.SetOnEntering(CALOR,[](){estadoClima = CALOR;});
  climaMachine.SetState(SIN_PERSONAS, false, true);
}

// TAREA: ACTUALIZAR MAQUINAS DE ESTADOS
/** @brief Evalua intrusiones, confirma el paso y actualiza las dos FSM. */
void tareaMaquina() {
  if (USAR_HALL_PUERTA && hallListo && !puertaCerrada &&
      estadoActual != ESTADO_OPEN && estadoActual != ESTADO_PUERTA &&
      estadoActual != ESTADO_ALR) {
    input = INTRUSION;
  }
  bool paso = USAR_HALL_PUERTA && estadoActual == ESTADO_PUERTA && puertaCerrada;
  if (paso) {
    confirmarPaso();
  }
  if (estadoActual == ESTADO_ALR && millis()-tiempoEstado >= BLOQUEO &&
      (!USAR_HALL_PUERTA || puertaCerrada)) {
    intentos = 0;
  }
  stateMachine.Update();
  input = NINGUNO;
  climaMachine.Update();
}

// TAREA: SENSORES
/** @brief Obtiene temperatura y humedad y conserva temporalmente la ultima lectura valida. */
void tareaDHT() {
  dhtIntentado = true;
  float h = dht.readHumidity();
  float t = dht.readTemperature();

  Serial.print("DHT T=");
  Serial.print(t,1);
  Serial.print(" C H=");
  Serial.print(h,1);
  Serial.print(" %: ");

  if (isfinite(t) && isfinite(h) &&
      t >= 0 && t <= 50 && h >= 0 && h <= 100) {
    temperatura = t;
    humedad = h;
    ultimaMedida = millis();
    ambienteValido = true;
    Serial.println("OK");
  } else if (ambienteValido && millis()-ultimaMedida < VIGENCIA_DHT) {
    Serial.println("ERROR; conserva ultima lectura valida");
  } else {
    ambienteValido = false;
    pmvValido = false;
    solicitudVentilador = false;
    climaDeseado = cantidad ? SIN_DATOS : SIN_PERSONAS;
    Serial.println("ERROR; sin lectura valida reciente");
  }
}
/** @brief Lee el NTC y LDR y reporta el estado del Hall por Serial. */
void tareaAnalogicos() {
  int adc = analogRead(PIN_NTC);
  luz = analogRead(PIN_LDR);
  // Diagnostico del Hall incluso cuando el teclado esta bloqueado.
  static unsigned long ultimoReporte = 0;
  if (millis()-ultimoReporte >= 1000UL) {
    ultimoReporte = millis();
    char mensaje[70];
    const char* puerta = !USAR_HALL_PUERTA ? "TEST" :
                         !hallListo ? "SIN CALIBRAR" :
                         puertaCerrada ? "CERRADA" : "ABIERTA";
    snprintf(mensaje,sizeof(mensaje),"Hall:%d %s N:%u V:%s",
             hall,puerta,(unsigned)cantidad,ventilador ? "ON" : "OFF");
    Serial.println(mensaje);
  }
  ntc = NAN;
  if (adc > 0 && adc < 1023) {
    float r = NTC_A_GND ? NTC_RSERIE*adc/(1023.0-adc) :
                          NTC_RSERIE*(1023.0-adc)/adc;
    ntc = 1.0/(1.0/298.15 + logf(r/NTC_R25)/NTC_BETA)-273.15;
  }
}

// FANGER: PMV Y PPD (sin trabajo mecanico externo).
// Temperatura radiante aproximada igual a temperatura del aire.
/** @brief Calcula el voto medio previsto de Fanger sin trabajo mecanico externo. */
float calcularPMV(float ta,float tr,float vr,float rh,float met,float clo) {
  float pa = rh*10.0*expf(16.6536-4030.183/(ta+235.0));
  float icl = 0.155*clo;
  float m = met*58.15;
  float mw = m;
  float fcl = icl <= 0.078 ? 1+1.29*icl : 1.05+0.645*icl;
  float hcf = 12.1*sqrtf(vr);
  float taa = ta+273.0;
  float tra = tr+273.0;
  float tcla = taa+(35.5-ta)/(3.5*(6.45*icl+0.1));
  float p1 = icl*fcl;
  float p2 = p1*3.96;
  float p3 = p1*100.0;
  float p4 = p1*taa;
  float p5 = 308.7-0.028*mw+p2*powf(tra/100.0,4);
  float xn = tcla/100.0;
  float xf = tcla/50.0;
  float hc = hcf;
  byte iter = 0;
  while (fabsf(xn-xf) > 0.00015 && iter < 150) {
    xf = (xf+xn)/2;
    float hcn = 2.38*powf(fabsf(100*xf-taa),0.25);
    hc = hcf > hcn ? hcf : hcn;
    xn = (p5+p4*hc-p2*powf(xf,4))/(100+p3*hc);
    iter++;
  }
  if (fabsf(xn-xf) > 0.00015 || !isfinite(xn)) {
    return NAN;
  }
  float tcl = 100*xn-273;
  float hl1 = 3.05*0.001*(5733-6.99*mw-pa);
  float hl2 = mw > 58.15 ? 0.42*(mw-58.15) : 0;
  float hl3 = 1.7*0.00001*m*(5867-pa);
  float hl4 = 0.0014*m*(34-ta);
  float hl5 = 3.96*fcl*(powf(xn,4)-powf(tra/100.0,4));
  float hl6 = fcl*hc*(tcl-ta);
  return (0.303*expf(-0.036*m)+0.028)*(mw-hl1-hl2-hl3-hl4-hl5-hl6);
}

/** @brief Calcula el porcentaje previsto de insatisfechos para un PMV. */
float calcularPPD(float voto) {
  return 100-95*expf(-0.03353*powf(voto,4)-0.2179*voto*voto);
}

// TAREA: CONFORT TERMICO
/** @brief Calcula PMV y PPD medios de ocupantes y solicita ventilacion. */
void tareaConfort() {
  errorCalculoPMV = false;
  pmvValido = false;
  solicitudVentilador = false;
  if (!cantidad) {
    climaDeseado = SIN_PERSONAS;
    return;
  }
  if (!ambienteValido || millis()-ultimaMedida >= VIGENCIA_DHT) {
    climaDeseado = SIN_DATOS;
    return;
  }
  float sumaPMV = 0;
  float sumaPPD = 0;
  float velocidad = ventilador ? V_ENCENDIDO : V_APAGADO;
  for (byte i = 0; i < N_USUARIOS; i++) {
    if (!presentes[i]) {
      continue;
    }
    Usuario &u = datos.usuarios[i];
    float vr = velocidad;
    if (u.met > 1.0) {
      vr += 0.3*(u.met-1.0);
    }
    float voto = calcularPMV(temperatura,temperatura,vr,humedad,u.met,u.clo);
    if (!isfinite(voto)) {
      errorCalculoPMV = true;
      Serial.println("PMV: error de calculo");
      climaDeseado = SIN_DATOS;
      return;
    }
    sumaPMV += voto;
    sumaPPD += calcularPPD(voto);
  }
  pmv = sumaPMV/cantidad;
  ppd = sumaPPD/cantidad;
  pmvValido = true;
  if (pmv > PMV_LIMITE) {
    climaDeseado = CALOR;
    solicitudVentilador = true;
  } else if (pmv < -PMV_LIMITE) {
    climaDeseado = FRIO;
  } else {
    climaDeseado = CONFORT;
    solicitudVentilador = ventilador && pmv > PMV_APAGAR;
  }
}

// TAREAS: ACTUADORES
/** @brief Controla el rele con histeresis, intervalo minimo y apagado de seguridad. */
void tareaVentilador() {
  bool objetivo = pmvValido && cantidad && solicitudVentilador &&
                  ambienteValido && millis()-ultimaMedida < VIGENCIA_DHT;
  if (objetivo == ventilador) {
    return;
  }
  bool inmediato = !pmvValido || !cantidad || climaDeseado == FRIO ||
                   !ambienteValido || millis()-ultimaMedida >= VIGENCIA_DHT;
  if (!inmediato && millis()-tiempoRele < MIN_RELE) {
    return;
  }
  ventilador = objetivo;
  tiempoRele = millis();
  digitalWrite(RELE,ventilador ? RELE_ON : RELE_OFF);
  Serial.println(ventilador ? "Ventilador: orden ON" : "Ventilador: orden OFF");
}

/** @brief Actualiza los colores del LED RGB segun el estado de acceso. */
void tareaIndicadores() {
  bool rojo = estadoActual == ESTADO_ERR || estadoActual == ESTADO_ALR;
  bool verde = estadoActual == ESTADO_OPEN || estadoActual == ESTADO_PUERTA;
  bool azul = !rojo && !verde;
  digitalWrite(LED_R,rojo ? LED_ON : LED_OFF);
  digitalWrite(LED_G,verde ? LED_ON : LED_OFF);
  digitalWrite(LED_B,azul ? LED_ON : LED_OFF);
}

/** @brief Activa o silencia el buzzer segun su tipo. */
void buzzerSalida(bool encendido) {
#if BUZZER_ACTIVO
  digitalWrite(BUZZER,encendido ? HIGH : LOW);
#else
  if (encendido) {
    tone(BUZZER,1000);
  } else {
    noTone(BUZZER);
  }
#endif
}

/** @brief Ejecuta los patrones sonoros por fases temporizadas. */
void tareaSonido() {
  if (pedido != SILENCIO) {
    sonidoActual = pedido;
    pedido = SILENCIO;
    faseSonido = 0;
    tiempoSonido = millis();
    buzzerSalida(true);
  }
  if (sonidoActual == SILENCIO) {
    return;
  }
  byte fila = sonidoActual-1;
  if (millis()-tiempoSonido < patrones[fila][faseSonido]) {
    return;
  }
  tiempoSonido = millis();
  faseSonido++;
  if (faseSonido >= pasos[fila]) {
    sonidoActual = SILENCIO;
    buzzerSalida(false);
    return;
  }
  buzzerSalida(faseSonido % 2 == 0);
}

// TAREA: LCD (16 caracteres por linea, sin parpadeo por clear()).
/** @brief Escribe una fila de 16 caracteres sin limpiar toda la pantalla. */
void escribirLCD(byte fila,const char* mensaje) {
  char texto[17];
  snprintf(texto,sizeof(texto),"%-16.16s",mensaje);
  lcd.setCursor(0,fila);
  lcd.print(texto);
}

/** @brief Presenta estados de acceso, sensores, PMV, PPD y hora de ingreso. */
void tareaLCD() {
  char a[17] = "";
  char b[17] = "";
  // El PMV permanece visible; las demas consultas duran 8 segundos.
  if (paginaLCD != 0 && paginaLCD != 3 && millis()-tiempoPagina >= 8000UL) {
    paginaLCD = cantidad > 0 ? 3 : 0;
  }

  if (estadoActual == ESTADO_ALR) {
    strcpy(a,"ALR Bloqueado");
    unsigned long trans = millis()-tiempoEstado;
    if (trans < BLOQUEO) {
      snprintf(b,sizeof(b),"%lus Hall:%d",(BLOQUEO-trans+999)/1000,hall);
    } else {
      snprintf(b,sizeof(b),"Hall:%d Cierre",hall);
    }
  } else if (estadoActual == ESTADO_ERR) {
    strcpy(a,"ERR Acceso");
    strcpy(b,"Denegado");
  } else if (estadoActual == ESTADO_OPEN || estadoActual == ESTADO_PUERTA) {
    if (!USAR_HALL_PUERTA) {
      strcpy(a,"OPEN Autorizado");
      unsigned long trans = millis()-tiempoEstado;
      unsigned long segundos = trans < AUTORIZACION ? (AUTORIZACION-trans+999)/1000 : 0;
      snprintf(b,sizeof(b),"Acceso %lus",segundos);
    } else {
      unsigned long limite = estadoActual == ESTADO_OPEN ? AUTORIZACION : LIMITE_PUERTA;
      unsigned long trans = millis()-tiempoEstado;
      unsigned long segundos = trans < limite ? (limite-trans+999)/1000 : 0;
      strcpy(a,"OPEN Autorizado");
      snprintf(b,sizeof(b),estadoActual == ESTADO_OPEN ? "Abra puerta %lus" : "Cierre %lus",segundos);
    }
  } else if (estadoActual == ESTADO_CLAVE || estadoActual == ESTADO_CAMBIO ||
             estadoActual == ESTADO_CONFIRMAR) {
    if (estadoActual == ESTADO_CLAVE && candidato >= 0) {
      snprintf(a,sizeof(a),"PIN %.11s",datos.usuarios[candidato].nombre);
    } else if (estadoActual == ESTADO_CAMBIO) {
      strcpy(a,"Cambie clave");
    } else {
      strcpy(a,"Confirme clave");
    }
    if (!digitos) {
      strcpy(b,"4 digitos + #");
    } else {
      for (byte i = 0; i < digitos; i++) {
        b[i] = '*';
      }
      if (digitos == 4) {
        strcpy(b+4,"  # OK");
      }
    }
  } else if (alta >= 0) {
    strcpy(a,"Registrar RFID");
    snprintf(b,sizeof(b),"%.11s",datos.usuarios[alta].nombre);
  } else if (paginaLCD == 1 && (!ambienteValido || millis()-ultimaMedida >= VIGENCIA_DHT)) {
    strcpy(a,"DHT sin lectura");
    strcpy(b,dhtIntentado ? "Revise Serial" : "Espere lectura");
  } else if (paginaLCD == 1) {
    char t[9],h[9];
    dtostrf(temperatura,1,1,t);
    dtostrf(humedad,1,0,h);
    snprintf(a,sizeof(a),"T:%.5sC H:%.3s%%",t,h);
    snprintf(b,sizeof(b),"N:%u %02u:%02u",(unsigned)cantidad,(unsigned)(minutoDia/60),(unsigned)(minutoDia%60));
  } else if (paginaLCD == 2) {
    char t[9];
    dtostrf(ntc,1,1,t);
    snprintf(a,sizeof(a),"NTC:%s L:%d",t,luz);
    snprintf(b,sizeof(b),"Hall:%d %s",hall,!USAR_HALL_PUERTA ? "TEST" :
             !hallListo ? "AJUSTE" : puertaCerrada ? "CERR" : "ABIE");
  } else if (paginaLCD == 3) {
    if (pmvValido && ambienteValido && millis()-ultimaMedida < VIGENCIA_DHT) {
      char v[9],p[9];
      dtostrf(pmv,1,2,v);
      dtostrf(ppd,1,0,p);
      snprintf(a,sizeof(a),"PMV:%.5s P:%.3s%%",v,p);
      const char* clima = estadoClima == CALOR ? "CALOR" :
                          estadoClima == FRIO ? "FRIO" : "CONF";
      snprintf(b,sizeof(b),"IDLE %s V:%s",clima,ventilador ? "ON" : "OFF");
    } else {
      strcpy(a,"PMV sin datos");
      if (!cantidad) {
        strcpy(b,"Sin ocupantes");
      } else if (!dhtIntentado) {
        strcpy(b,"Espere DHT11");
      } else if (!ambienteValido || millis()-ultimaMedida >= VIGENCIA_DHT) {
        strcpy(b,"DHT error Serial");
      } else if (errorCalculoPMV) {
        strcpy(b,"Error calculo");
      } else {
        strcpy(b,"Calculo no listo");
      }
    }
  } else if (paginaLCD == 4) {
    if (ultimoIngreso >= 0) {
      snprintf(a,sizeof(a),"Ing:%.11s",datos.usuarios[ultimoIngreso].nombre);
      imprimirHora(horaIngreso[ultimoIngreso],b,sizeof(b));
    } else {
      strcpy(a,"Ultimo ingreso");
      strcpy(b,"Sin registros");
    }
  } else if (!horaValida) {
    strcpy(a,"IDLE Ajuste hora");
    strcpy(b,"Serial T0800");
  } else if (USAR_HALL_PUERTA && !hallListo) {
    strcpy(a,"IDLE Hall");
    strcpy(b,"Calibre sensor");
  } else {
    bool registrada = false;
    for (byte i = 0; i < N_USUARIOS; i++) {
      if (datos.usuarios[i].longitudUid) {
        registrada = true;
      }
    }
    if (!registrada) {
      strcpy(a,"IDLE Sin RFID");
      strcpy(b,"Serial R1 R2 R3");
    } else {
      strcpy(a,"IDLE Pase RFID");
      strcpy(b,pedirTarjeta ? "Primero tarjeta" : "A:PMV C:Hora");
    }
  }
  escribirLCD(0,a);
  escribirLCD(1,b);
}

// SETUP: INICIALIZAR PERIFERICOS Y TAREAS
/** @brief Inicializa perifericos, datos persistentes, FSM y tareas. */
void setup() {
  // Salidas seguras antes de arrancar los perifericos.
  digitalWrite(RELE,RELE_OFF);
  pinMode(RELE,OUTPUT);
  digitalWrite(BUZZER,LOW);
  pinMode(BUZZER,OUTPUT);
  pinMode(LED_R,OUTPUT);
  pinMode(LED_G,OUTPUT);
  pinMode(LED_B,OUTPUT);
  digitalWrite(LED_R,LED_OFF);
  digitalWrite(LED_G,LED_OFF);
  digitalWrite(LED_B,LED_OFF);
  pinMode(PIN_HALL,INPUT);
  pinMode(PIN_NTC,INPUT);
  pinMode(PIN_LDR,INPUT);

  Serial.begin(9600);
  lcd.begin(16,2);
  escribirLCD(0,"Iniciando...");
  escribirLCD(1,"Confort termico");

  cargarUsuarios();

#if RESTABLECER_CLAVES
  strcpy(datos.usuarios[0].clave, "1234");
  strcpy(datos.usuarios[1].clave, "5678");
  strcpy(datos.usuarios[2].clave, "9012");

  for (byte i = 0; i < N_USUARIOS; i++) {
    datos.usuarios[i].usos = 0;
  }

  guardarPendiente = true;
  Serial.println("Claves restablecidas. Espere guardado EEPROM.");
#endif

  SPI.begin();
  rfid.PCD_Init();
  dht.begin();
  configurarMaquina();
  configurarMaquinaClima();

  relojAnterior = millis();
  tiempoRele = millis()-MIN_RELE;
  Serial.println("Sistema listo. Serial: 9600, nueva linea.");
  Serial.println("T0800 = ajustar hora (use hora actual); R1/R2/R3 = registrar tarjetas.");
  if (!USAR_HALL_PUERTA) {
    Serial.println("MODO PRUEBA SIN IMAN: Hall solo monitoreo, sin alarma de puerta.");
  }

  tHall.Start();
  tRFID.Start();
  tTeclado.Start();
  tMaquina.Start();
  tDHT.Start();
  tAnalogicos.Start();
  tConfort.Start();
  tVentilador.Start();
  tIndicadores.Start();
  tSonido.Start();
  tLCD.Start();
  tReloj.Start();
  tEEPROM.Start();
}

// LOOP: SOLO ACTUALIZAR TAREAS
/** @brief Actualiza las trece tareas cooperativas sin esperas explicitas. */
void loop() {
  tReloj.Update();
  tHall.Update();
  tRFID.Update();
  tTeclado.Update();
  tMaquina.Update();
  tDHT.Update();
  tAnalogicos.Update();
  tConfort.Update();
  tVentilador.Update();
  tIndicadores.Update();
  tSonido.Update();
  tLCD.Update();
  tEEPROM.Update();
}
