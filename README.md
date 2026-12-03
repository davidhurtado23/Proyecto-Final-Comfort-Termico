# Sistema de Control de Acceso y Confort Térmico

Proyecto final de la asignatura **Arquitectura Computacional**, del programa de Ingeniería de Sistemas de la Universidad del Cauca.

El proyecto implementa un sistema embebido sobre Arduino Mega 2560 que integra el control de acceso mediante autenticación RFID y PIN con la regulación automática de la ventilación basada en el modelo de confort térmico de Fanger (PMV y PPD).

## Video demostrativo

https://youtube.com/shorts/_1HGlqnoo-w?si=xqhj8BZuWWNPxlGW

## Funcionalidades

- Autenticación en dos etapas mediante tarjeta RFID y PIN individual de cuatro dígitos.
- Control de acceso según el perfil y la franja horaria del usuario.
- Renovación obligatoria del PIN después de cuatro usos (ingresos o salidas).
- Bloqueo de seguridad de 30 segundos tras tres intentos fallidos y detección de intrusiones mediante sensor Hall.
- Registro de ocupación y consulta de la hora del último ingreso.
- Almacenamiento persistente de perfiles, credenciales y contadores mediante EEPROM.
- Monitoreo de temperatura, humedad, iluminación y estado de la puerta.
- Cálculo del PMV y PPD de los ocupantes y activación automática del ventilador.
- Interfaz LCD 16x2, indicadores LED RGB y señales sonoras diferenciadas por usuario.

## Arquitectura del software

El firmware está desarrollado en C++ para Arduino y utiliza programación cooperativa mediante `AsyncTaskLib` y `StateMachineLib`, ambas de Luis Llamas.

| Elemento | Descripción |
| --- | --- |
| Tareas periódicas | 13 tareas cooperativas para sensores, autenticación, actuadores, LCD, reloj y EEPROM. |
| FSM de acceso | 8 estados y 24 transiciones. |
| FSM de confort térmico | 5 estados y 20 transiciones. |
| Temporización | Uso de `millis()` y tareas periódicas, sin `delay()` en el código propio. |
| Persistencia | Memoria EEPROM integrada en el Arduino. |

### Control de confort térmico

El PMV (*Predicted Mean Vote*) estima la sensación térmica, mientras que el PPD (*Predicted Percentage of Dissatisfied*) estima el porcentaje de personas insatisfechas. El sistema calcula ambos indicadores para cada ocupante y promedia los resultados.

| Condición | Estado | Acción |
| --- | --- | --- |
| PMV < -0,5 | FRÍO | Apagar ventilador. |
| -0,5 ≤ PMV ≤ 0,5 | CONFORT | Mantenerlo encendido únicamente si ya estaba activo y PMV > 0,3. |
| PMV > 0,5 | CALOR | Solicitar encendido del ventilador. |
| Sin ocupantes | SIN_PERSONAS | Apagar ventilador. |
| Sin datos válidos | SIN_DATOS | Apagar ventilador. |

Los cambios normales del relé respetan un intervalo mínimo de 10 segundos. El apagado de seguridad es inmediato ante ausencia de ocupantes, falta de datos válidos o frío.

## Componentes y conexiones

| Componente | Pines del Arduino Mega 2560 |
| --- | --- |
| RFID MFRC522 | SS: 53, SCK: 52, MOSI: 51, MISO: 50, RST: 47 |
| Teclado matricial 4x4 | Filas: 36, 38, 40, 42; columnas: 44, 46, 48, 49 |
| DHT11 | D7 |
| Termistor NTC | A0 |
| Fotorresistencia LDR | A1 |
| Sensor Hall KY-024 | A2 |
| LCD 16x2 | RS: 12, E: 11, D4–D7: 5, 4, 3, 2 |
| LED RGB | R: 26, G: 24, B: 25 |
| Buzzer activo HW-512 | D8 |
| Relé y ventilador | D9 (relé activo alto, contactos COM/NO) |

> **Precaución:** alimentar el MFRC522 a 3,3 V y adaptar las señales de 5 V que recibe. El ventilador de 12 V requiere una fuente externa de 12 V DC y contactos de relé adecuados a su corriente. No conectar los 12 V a los pines del Arduino ni al circuito de control de 5 V.

## Perfiles de usuario

| Perfil | Horario de ingreso | met | clo |
| --- | --- | --- | --- |
| Gerente | 07:00–20:00 | 1,2 | 1,0 |
| Coordinador | 08:00–18:00 | 1,6 | 0,7 |
| Operario | 06:00–17:00 | 2,0 | 0,6 |

Los usuarios presentes pueden registrar su salida fuera de la franja horaria. Las credenciales predeterminadas del código son exclusivamente de demostración.

## Instalación y ejecución

1. Descargar o clonar el repositorio.
2. Abrir [`ConfortTermico.ino`](ConfortTermico.ino) en Arduino IDE. Si se solicita, crear la carpeta `ConfortTermico` para alojar el sketch.
3. Instalar las librerías requeridas: `LiquidCrystal`, `Keypad`, `MFRC522`, `DHT sensor library` y sus dependencias, `AsyncTaskLib` y `StateMachineLib`. `SPI` y `EEPROM` forman parte del entorno Arduino AVR.
4. Seleccionar la placa **Arduino Mega or Mega 2560** y el puerto correspondiente.
5. Verificar las conexiones, calibrar el Hall con y sin imán y comprobar la polaridad de activación del relé antes de alimentar el ventilador.
6. Compilar y cargar el programa.
7. Abrir el monitor serial a **9600 baudios**, con terminación de nueva línea, configurar la hora y registrar las tarjetas.

### Comandos del monitor serial

| Comando | Función |
| --- | --- |
| `T0800` | Ajustar la hora a las 08:00 (formato `THHMM`). |
| `R1` | Registrar tarjeta del Gerente. |
| `R2` | Registrar tarjeta del Coordinador. |
| `R3` | Registrar tarjeta del Operario. |
| `L` | Consultar el estado de registro de los perfiles. |
| `X` | Cancelar el registro de tarjeta. |

Para sustituir una tarjeta registrada se debe habilitar `MODO_ALTA = 1` en el código; después del registro, se recomienda volver a `0`.

### Uso del teclado

| Tecla | Función |
| --- | --- |
| `A` | Consultar PMV, PPD y sensores desde IDLE. |
| `B` | Regresar a la pantalla principal desde IDLE. |
| `C` | Consultar el último ingreso desde IDLE. |
| `0–9` | Digitar el PIN durante la autenticación. |
| `#` | Confirmar PIN. |
| `*` | Borrar los dígitos ingresados. |
| `D` | Cancelar la autenticación. |

## Pruebas y resultados

Según el informe final del proyecto, se ejecutaron satisfactoriamente 17 pruebas funcionales relacionadas con la lectura de sensores, autenticación, restricciones horarias, alarmas, renovación de claves, persistencia EEPROM y control de ventilación.

Durante las pruebas de ventilación se registró un PMV de 1,34 y un PPD del 42 %, con el ventilador activo. Estos resultados evidencian la activación del sistema ante condiciones de calor, aunque no demuestran que se haya alcanzado la zona de confort.

## Alcance y limitaciones

- La cerradura se representa mediante el LED RGB; no se implementa una cerradura física.
- La temperatura radiante se aproxima a la temperatura del aire y la velocidad del aire se estima.
- El reloj y la ocupación se mantienen en RAM; se requiere configurar la hora después de reiniciar.
- El prototipo no incluye calefacción ni regulación variable de la velocidad del ventilador.
- Es un prototipo académico, no un sistema de seguridad certificado para producción.

## Integrantes

- Santiago Andres Caicedo
- David Santiago Hurtado
- Miguel Angel Hurtado
- Jose Manuel Gaviria

**Docente:** Fulvio Yesid Vivas Cantero  
**Asignatura:** Arquitectura Computacional  
**Programa:** Ingeniería de Sistemas  
**Institución:** Universidad del Cauca  
**Lugar:** Popayán, Cauca, Colombia  
**Año:** 2026

## Referencia

- [Método de Fanger para la evaluación del confort térmico — Ergonautas, Universidad Politécnica de Valencia](https://www.ergonautas.upv.es/metodos/fanger/fanger-ayuda.php)
