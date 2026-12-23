/**
 * Copyright (c) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

function createContainers() {
    const containers = {};
    for (const name of ["ArrayList", "Deque", "HashMap", "HashSet", "LightWeightMap", "LightWeightSet",
                        "LinkedList", "List", "PlainArray", "Queue", "Stack", "TreeMap", "TreeSet", "Vector"]) {
        const Container = ArkPrivate.Load(ArkPrivate[name]);
        containers[name] = new Container();
    }
    containers.Map = new Map();
    containers.Set = new Set();
    containers.SendableMap = new SendableMap();
    containers.SendableSet = new SendableSet();
    containers.WeakMap = new WeakMap();
    containers.WeakSet = new WeakSet();
    return containers;
}

function createExtras(containers, keys) {
    function* values() {
        yield 42;
    }
    const sparseMap = new Map([[0, 0], [1, 1], [2, 2], [3, 3]]);
    const sparseSet = new Set([0, 1, keys[2], 3]);
    sparseMap.delete(1);
    sparseSet.delete(1);
    return {
        sparseMap,
        sparseSet,
        constructorFunction: function Example() {},
        sharedTyped: new SendableUint8Array([1, 2, 3]),
        numberFormat: new Intl.NumberFormat("en"),
        buffer: new ArrayBuffer(3),
        sharedBuffer: new SharedArrayBuffer(3),
        proxy: new Proxy({}, {}),
        promise: Promise.resolve(42),
        generator: values(),
        generatorFunction: values,
        mapIterator: containers.Map.entries(),
        setIterator: containers.Set.values(),
        arrayIterator: keys.values(),
        stringIterator: "text"[Symbol.iterator](),
        typed: new Uint16Array([1, 2, 3]),
        accessor: {
            get value() { return 42; },
            set value(n) { this.current = n; },
            [Symbol("field")]: 7
        }
    };
}

function inspectCollections() {
    const containers = createContainers();
    const keys = [];
    for (let index = 0; index < 6; ++index) {
        keys.push({index});
        for (const name of ["HashMap", "LightWeightMap", "TreeMap", "Map", "SendableMap"]) {
            containers[name].set(String(index), index);
        }
        for (const name of ["ArrayList", "HashSet", "LightWeightSet", "LinkedList", "List", "Queue",
                            "TreeSet", "Vector", "Set", "SendableSet"]) {
            containers[name].add(index);
        }
        containers.Deque.insertEnd(index);
        containers.Stack.push(index);
        containers.PlainArray.add(index, String(index));
        containers.WeakMap.set(keys[index], index);
        containers.WeakSet.add(keys[index]);
    }
    const extras = createExtras(containers, keys);
    inspect();
    return [keys, containers, extras];
}

inspectCollections();

function inspectReceiver() {
    "use strict";
    inspect(this);
}

for (const receiver of [true, 42, "sample", inspectReceiver, {}]) {
    inspectReceiver.call(receiver);
}
