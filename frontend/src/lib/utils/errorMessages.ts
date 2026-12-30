// Error codes from the hub's HTTP API and its WebSocket error messages, as user-facing text
const errorMessages: Record<string, string> = {
  // Account linking
  CodeRequired: 'Code required',
  InvalidCodeLength: 'Invalid code length',
  NoInternetConnection: 'No internet connection',
  InvalidCode: 'Invalid code',
  RequestFailed: 'Could not reach the server (check DNS/TLS/connection)',
  RequestTimedOut: 'Request to the server timed out',
  ServerError: 'Server returned an unexpected response',
  InvalidResponse: 'Server sent an invalid response',
  ConfigSaveFailed: 'Failed to save the auth token to the device',
  // GPIO
  InvalidPin: 'Invalid pin',
  PinInUse: 'Pin is used by the E-Stop',
  // WiFi
  MissingSsid: 'Network name is required',
  InvalidSsid: 'Network name must be 1-32 bytes',
  PasswordTooShort: 'Password must be at least 8 characters',
  PasswordTooLong: 'Password must be at most 63 characters',
  too_many_credentials:
    'The hub has no room for another WiFi network; forget one you no longer use first',
  // OTA
  InvalidChannel: 'Invalid update channel',
  // Access point
  InvalidApSsid: "Network name must be 1-32 bytes, without '|' or control characters",
  InvalidApPassword: 'Password must be printable ASCII characters (no accents or emoji)',
  // Generic
  MissingParam: 'Missing parameter',
  InvalidParam: 'Invalid value',
  RateLimited: 'Too many requests',
  InternalError: 'Internal error',
};

/** The text for an error code from the hub. An unknown one is shown as-is; the hub also sends ready-made sentences. */
export function describeError(code: unknown): string {
  if (typeof code !== 'string' || !code) return 'Unknown error';
  return errorMessages[code] ?? code;
}
