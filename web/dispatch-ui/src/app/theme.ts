import { definePreset } from '@primeuix/themes';
import Aura from '@primeuix/themes/aura';

/**
 * Aqua blue: navigation, actions and highlights. A deep teal-blue reads calm and dependable on
 * the top bar; lighter aqua steps carry focus rings and links on dark surfaces. Never used for risk.
 */
const aqua = {
  50: '#ecfbfd',
  100: '#cff4f9',
  200: '#a2e7f1',
  300: '#67d3e6',
  400: '#2cb8d2',
  500: '#0f9ab8',
  600: '#0b7c99',
  700: '#0c637c',
  800: '#0f5166',
  900: '#114456',
  950: '#062b38',
};

/** Asphalt slate surfaces, light to dark. */
const asphalt = {
  0: '#ffffff',
  50: '#f3f5f7',
  100: '#e6e9ed',
  200: '#cdd3da',
  300: '#a9b2bd',
  400: '#7c8794',
  500: '#5b6572',
  600: '#434c57',
  700: '#323942',
  800: '#252b33',
  900: '#1b2026',
  950: '#14181d',
};

/**
 * Aura re-tinted for a dispatch console: aqua blue on asphalt slate. Risk colours (red, amber) are deliberately NOT the primary,
 * so they keep their meaning everywhere they appear.
 */
export const TerravisionPreset = definePreset(Aura, {
  semantic: {
    primary: aqua,
    colorScheme: {
      light: { surface: asphalt },
      dark: { surface: asphalt },
    },
  },
});
