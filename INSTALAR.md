# Instalar Planos DWG en el móvil

No hace falta ordenador, ni cuenta de GitHub, ni compilar nada.
**El mismo contenido, con dibujos y para imprimir:**
[Manual de instalación en PDF](docs/Manual-de-instalacion.pdf).

**Necesitas** un móvil o tableta con Android 8 o posterior y procesador ARM de 64
bits, que es lo que llevan casi todos desde 2017. En iPhone no funciona.

1. En el móvil, abre la
   [página de la última versión](https://github.com/marcusausias/App-Lectura-DWG/releases/latest).
2. En **Assets**, toca **`PlanosDWG.apk`** y acepta la descarga. Es normal que el
   navegador advierta de que este tipo de archivo puede ser dañino: lo dice de
   cualquier app que no venga de Google Play.
3. Abre el archivo descargado. La primera vez, Android pedirá permiso para
   instalar apps desde el navegador: toca **Ajustes**, activa **Permitir desde
   esta fuente** y vuelve atrás.
4. Toca **Instalar** y después **Abrir**.

## Actualizar

Repite los mismos pasos con la versión nueva. Se instala encima y **conserva las
mediciones**. No desinstales la anterior: desinstalar las borra.

## Si algo falla

| Mensaje | Qué hacer |
|---|---|
| «No se ha instalado la aplicación porque entra en conflicto con un paquete» | Hay una versión firmada con otra clave. Exporta antes las mediciones a CSV, desinstala y vuelve a instalar |
| «La aplicación no es compatible con tu teléfono» | El móvil es de 32 bits o tiene un Android anterior a 8 |
| Play Protect avisa de que no conoce la app | Es lo normal en una app que no está en Google Play. Toca **Más detalles** e **Instalar de todos modos** |
| No aparece el permiso de instalar | *Ajustes → Aplicaciones → Acceso especial → Instalar aplicaciones desconocidas* y elige tu navegador |

## Compilarla tú

- [Compilar paso a paso](docs/COMPILAR-PASO-A-PASO.md), si no lo has hecho nunca.
- [Detalle técnico](docs/CONSTRUIR.md).
