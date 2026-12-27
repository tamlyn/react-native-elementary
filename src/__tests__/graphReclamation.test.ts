import { el } from '@elemaudio/core';
import type { NativeRenderer } from '../index';

const mockApply = jest.fn();
const mockCollect = jest.fn();
jest.mock('../NativeElementary', () => ({
  applyInstructions: mockApply,
  collectGarbage: mockCollect,
}));

let core: NativeRenderer;
beforeEach(() => {
  jest.resetModules();
  jest.resetAllMocks();
  core = new (require('../index').NativeRenderer)();
});

it('prunes before a queued revisit computes its diff, including renderWithOptions', async () => {
  const a = el.const({ key: 'first', value: 1 });
  await core.render(a);
  await core.render(0);
  let finish!: (ids: number[]) => void;
  mockCollect.mockReturnValue(new Promise((resolve) => (finish = resolve)));
  const gc = core.collectGarbage();
  const duplicate = core.collectGarbage();
  const revisit = core.renderWithOptions(
    { rootFadeInMs: 0, rootFadeOutMs: 0 },
    a
  );
  expect(mockApply).toHaveBeenCalledTimes(2);
  expect(mockCollect).toHaveBeenCalledTimes(1);
  expect(mockCollect).toHaveBeenCalledWith(2);
  finish([a.hash]);
  await expect(gc).resolves.toBe(1);
  await expect(duplicate).resolves.toBe(1);
  await revisit;
  expect(JSON.parse(mockApply.mock.calls[2][0])).toContainEqual([
    0,
    a.hash,
    'const',
  ]);
});

it('waits before modifying a ref that was just pruned', async () => {
  const [node, set] = core.createRef('const', { value: 1 }, []);
  await core.render(node);
  await core.render(0);
  mockCollect.mockResolvedValue([node.hash]);
  const gc = core.collectGarbage();
  const update = set({ value: 2 });
  await gc;
  await expect(update).rejects.toThrow(/mounted/);
  expect(mockApply).toHaveBeenCalledTimes(2);
});

it('rejects non-owners and competing renderers without changing ordinary renders', async () => {
  const second = new (require('../index').NativeRenderer)();
  await expect(core.collectGarbage()).rejects.toThrow(/sole/);
  await core.render(0);
  await expect(second.collectGarbage()).rejects.toThrow(/sole/);
  await second.render(1);
  await expect(core.collectGarbage()).rejects.toThrow(/sole/);
  expect(mockCollect).not.toHaveBeenCalled();
  expect(mockApply).toHaveBeenCalledTimes(2);
});

it('defers competing submissions until the owner has finished pruning', async () => {
  await core.render(1);
  const other = new (require('../index').NativeRenderer)();
  mockCollect.mockResolvedValueOnce([]);
  const gc = core.collectGarbage();
  const competing = other.render(2);
  expect(mockApply).toHaveBeenCalledTimes(1);
  await expect(other.collectGarbage()).rejects.toThrow(/sole/);
  await gc;
  await competing;
  expect(mockApply).toHaveBeenCalledTimes(2);
  await expect(core.collectGarbage()).rejects.toThrow(/sole/);
});

it('rejects a malformed reply without partially pruning', async () => {
  await core.render(1);
  const prune = jest.spyOn(core, 'prune');
  mockCollect.mockResolvedValueOnce([-1, 2147483648]);
  await expect(core.collectGarbage()).rejects.toThrow(/Invalid native/);
  expect(prune).not.toHaveBeenCalled();
  await expect(core.render(1)).rejects.toThrow(/Invalid native/);
});

it('allows retry after a refusal before native mutation', async () => {
  await core.render(0);
  mockCollect.mockRejectedValueOnce(
    Object.assign(new Error('running'), { code: 'E_GC_UNAVAILABLE' })
  );
  const gc = core.collectGarbage();
  const render = core.render(1);
  await expect(gc).rejects.toThrow('running');
  await render;
  mockCollect.mockResolvedValueOnce([]);
  await expect(core.collectGarbage()).resolves.toBe(0);
  expect(mockCollect).toHaveBeenLastCalledWith(2);
});

it('blocks later diffs if Android cannot allocate the post-GC reply', async () => {
  await core.render(0);
  const failure = Object.assign(new Error('Missing graph collection reply'), {
    code: 'E_GC_FAILED',
  });
  mockCollect.mockRejectedValueOnce(failure);
  await expect(core.collectGarbage()).rejects.toBe(failure);
  await expect(core.render(1)).rejects.toBe(failure);
  expect(mockApply).toHaveBeenCalledTimes(1);
});

it('fails closed on an unknown native outcome instead of diffing a stale graph', async () => {
  await core.render(0);
  mockCollect.mockRejectedValueOnce(new Error('lost reply'));
  const gc = core.collectGarbage();
  const queued = core.render(1);
  await expect(gc).rejects.toThrow('lost reply');
  await expect(queued).rejects.toThrow('lost reply');
  await expect(core.render(2)).rejects.toThrow('lost reply');
  expect(mockApply).toHaveBeenCalledTimes(1);
});
