import { cleanup, fireEvent, render, screen, waitFor } from '@testing-library/svelte';
import { afterEach, expect, it, vi } from 'vitest';
import RfSkewSetting from './RfSkewSetting.svelte';

vi.mock('svelte-sonner', () => ({ toast: { success: vi.fn(), error: vi.fn() } }));
vi.mock('#lib/stores/index.js', () => ({ hubState: {} }));

afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
});

it('loads the saved skew and only submits valid changes, including a reset', async () => {
  const fetch = vi
    .fn()
    .mockResolvedValueOnce(Response.json({ skewUs: 50 }))
    .mockResolvedValueOnce(Response.json({ skewUs: -25 }))
    .mockResolvedValueOnce(Response.json({ skewUs: 0 }));
  vi.stubGlobal('fetch', fetch);
  render(RfSkewSetting);
  const input = await screen.findByRole('spinbutton', { name: 'Offset (µs)' });
  const save = screen.getByRole('button', { name: 'Save' });
  expect(input).toHaveValue(50);
  expect(save).toBeDisabled();
  for (const value of ['101', '-101', '0.5', '']) {
    await fireEvent.input(input, { target: { value } });
    expect(save).toBeDisabled();
  }
  await fireEvent.input(input, { target: { value: '-25' } });
  await fireEvent.click(save);
  await screen.findByText(/Saved: -25 µs/);
  expect(fetch).toHaveBeenLastCalledWith(
    expect.stringMatching(/rf\/skew\?skewUs=-25$/),
    expect.objectContaining({ method: 'PUT' })
  );
  await fireEvent.click(screen.getByText('Reset to 0'));
  expect(fetch).toHaveBeenCalledTimes(2);
  await fireEvent.click(save);
  await screen.findByText(/Saved: 0 µs/);
});

it('allows retry after load failure and keeps edits after a failed save', async () => {
  vi.stubGlobal(
    'fetch',
    vi
      .fn()
      .mockRejectedValueOnce(new Error())
      .mockResolvedValueOnce(Response.json({ skewUs: 0 }))
      .mockResolvedValueOnce(Response.json({ error: 'InternalError' }, { status: 500 }))
  );
  render(RfSkewSetting);
  await fireEvent.click(await screen.findByText('Retry loading RF timing'));
  const input = await screen.findByRole('spinbutton');
  await fireEvent.input(input, { target: { value: '100' } });
  const save = screen.getByRole('button', { name: 'Save' });
  await fireEvent.click(save);
  await waitFor(() => expect(save).toBeEnabled());
  expect(input).toHaveValue(100);
  expect(screen.getByText(/Saved: 0 µs/)).toBeInTheDocument();
});
