import { definePreset } from '@primeuix/themes';
import Aura from '@primeuix/themes/aura';

/** Highway-sign green: navigation and actions. Never used for risk. */
const sign = {
  50: '#ecf8f1',
  100: '#cfeedd',
  200: '#a2dcbf',
  300: '#6cc49b',
  400: '#3aa877',
  500: '#1e8a5a',
  600: '#176f49',
  700: '#13593c',
  800: '#104731',
  900: '#0d3a28',
  950: '#06211a',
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
 * Aura re-tinted for a dispatch console. Risk colours (red, amber) are deliberately NOT the primary,
 * so they keep their meaning everywhere they appear.
 */
export const TerravisionPreset = definePreset(Aura, {
  semantic: {
    primary: sign,
    colorScheme: {
      light: { surface: asphalt },
      dark: { surface: asphalt },
    },
  },
});
