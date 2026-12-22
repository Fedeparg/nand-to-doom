# nand-to-doom: encargo

Un ordenador entero desde cero, de la puerta lógica a Doom, que funciona en una pestaña del navegador. Todo lo que va del chip al escritorio es código nuestro.

## Capas

| Capa | Qué se implementa | Juez |
|---|---|---|
| Lenguaje de hardware | HDL propio, con elaboración a puertas y simulador fiel al circuito | tests propios y equivalencia |
| Chip | CPU RISC-V (propuesta: RV32IMA, modos M/S/U, Sv32), cachés, MMU, interrupciones, vídeo, sonido, disco, red, teclado y ratón | riscv-tests y riscv-arch-test |
| Emulador rápido | La misma máquina para jugar; nativo y en WebAssembly | instrucción a instrucción contra el circuito y contra QEMU |
| Compilador | C completo con optimizador, ensamblador, enlazador ELF y libc | gcc c-torture, c-testsuite y programas aleatorios (Csmith) contra GCC |
| Sistema operativo | Arranque, kernel, procesos, memoria virtual, sistema de archivos con journal, TCP/IP y shell | tests POSIX, fuzzing y cortes de corriente simulados |
| Escritorio | Ventanas, terminal, editor y navegador web sencillo | pruebas de extremo a extremo con capturas |
| Final | Doom compilado con nuestro compilador, sobre nuestro sistema y nuestra máquina, en el navegador | partida jugable; demo reproducida y comparada con una referencia |

**Jefe final:** el sistema se recompila a sí mismo dentro de sí mismo, con punto fijo (dos generaciones idénticas byte a byte). **Extra:** un modelo de lenguaje pequeño corriendo encima.

## Decisiones de partida (cámbialas solo con motivo escrito)

- HDL, simuladores y herramientas del anfitrión en Rust, con las mínimas dependencias.
- **Compilador, libc, kernel y programas en C**, para poder autoalojarse. Se arranca con GCC y después se compila con el nuestro.
- Código propio de verdad: no se copia ni traduce código de compiladores, kernels o CPU existentes. Las especificaciones públicas sí se usan. Las suites y herramientas de terceros solo hacen de juez.
- Doom (código GPL, por ejemplo doomgeneric) y los datos de Freedoom son de terceros: se descargan con un script, con versión y licencia anotadas, y solo se escribe la capa de adaptación.
- El circuito será demasiado lento para jugar: se juega en el emulador rápido, y se demuestra por comparación que ambos se comportan igual. No se presenta uno como si fuera el otro.

## Orden

1. **Contratos primero:** ISA y extensiones, mapa de memoria, dispositivos, ABI, formato ejecutable, llamadas al sistema, imagen de disco e interfaz WASM.
2. **Esqueleto que camina, esta noche:** un «hola mundo» mínimo en C que atraviese todas las capas (compilador propio, kernel, circuito y emulador rápido, navegador).
3. **Equipos en paralelo**, uno por capa. Cada uno avanza contra GCC o QEMU sin esperar a los demás.
4. **Integración continua** de la pila propia y sustitución progresiva de las muletas.
5. Doom, escritorio, autoalojamiento y extras.

## Hecho significa

- `make demo` (o equivalente) levanta la página local, arranca el sistema y permite jugar a Doom.
- Una tabla generada automáticamente con las suites externas: superados, fallados y excluidos, con el motivo de cada exclusión.
- README con capturas, arquitectura y límites honestos.

## Cómo trabajar (común a los dos proyectos hermanos)

**Autorización.** Fede ha dado libertad total dentro de este repo: commits, ramas, push, PR y merges sin preguntar. Fuera de este repo, nada: ni otros proyectos de `~/dev`, ni el NAS o su GPU, ni despliegues, publicaciones, cuentas o gasto de dinero. El reseteo de cuota y el uso extra los gestiona solo él.

**Orquestación.** Tú (Fable) decides arquitectura, contratos, reparto, integración y arbitraje. Implementan los subagentes. Fede ha pedido expresamente ajustar modelo y esfuerzo a cada tarea:

| Trabajo | Modelo y esfuerzo orientativos |
|---|---|
| Arquitectura, integración difícil, arbitraje | tú; un subagente Fable solo de forma excepcional |
| Piezas difíciles y revisión adversarial | Opus, medium o high |
| Implementación con contrato y tests claros | Sonnet, medium |
| Tareas mecánicas, inventarios, formato, datos | Haiku o Sonnet, low |

No uses `max`; `xhigh` solo si un problema concreto ha resistido un intento normal. No hay tope de gasto, pero cada agente debe tener un entregable verificable. No inventes trabajo para gastar cuota.

**Paralelismo.** Lanza muchos agentes cuando las piezas sean independientes y con ficheros disjuntos. Quien escriba código trabaja en su propio worktree y rama. Fusiona pronto y a menudo; `main` siempre en verde. Puedes usar la herramienta Workflow: Fede ha pedido orquestación con multitud de agentes.

**La máquina es el cuello de botella.** 6 núcleos y 11 GB de RAM (unos 5 libres), compartidos con el proyecto hermano. Todo lo pesado (compilar, suites, simulaciones, procesar datos) pasa por `tools/heavy <orden>`: un turno por proyecto, con límite de memoria y 3 hilos. Pensar, leer y escribir no necesita turno. No pares procesos que no hayas arrancado tú.

**Disco.** Hay unos 300 GB libres para los dos proyectos. Tope de 120 GB por proyecto, contando worktrees, `target/`, datos e imágenes Docker propias. Un worktree fusionado se borra con su `target/`. Si quedan menos de 40 GB libres en `/`, para lo pesado y limpia. Borra solo lo que haya creado este proyecto: nada de `docker system prune`.

**Instalaciones.** Usa imágenes Docker con versión fijada o instalaciones de usuario (rustup, uv). Evita sudo.

**Calidad.** Un revisor distinto del autor para cada pieza importante. El juez es externo siempre que exista. Nunca se debilita un test para que pase; lo que falle se cuenta en `STATUS.md`. Los resultados se reproducen con una orden.

**Git.** Commits pequeños, uno por paso lógico, sin líneas de atribución. Código, commits y documentación técnica en inglés; con Fede, en español. CI de GitHub ligera (los minutos de repos privados son limitados); las suites largas, en local. Nada de secretos ni datos pesados en git.

**Continuidad.** Mantén `STATUS.md` al día: qué funciona (con la orden que lo demuestra), qué está en curso, qué sigue y los problemas conocidos; y `DECISIONS.md` con las decisiones y sus motivos. Haz push con frecuencia. Si se agota la cuota o se corta la sesión, otra debe poder seguir solo con esos ficheros.

**Autonomía.** No esperes respuestas de Fede: ante la duda, elige, anótalo y sigue. Pregunta solo si algo exige salir de los límites de arriba.

**Horario.** Empezado la noche del 22 al 23 de diciembre de 2026. La cuota semanal se renueva el 24 a las 00:00 (hora peninsular) y Fede puede resetearla hasta el 25 a las 8:59. Busca un resultado enseñable para el 25 a las 8:00 y sigue después si queda trabajo con sentido.
