/* Copyright 2017 The TensorFlow Authors. All Rights Reserved.
   Copyright 2020 NXP

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
==============================================================================*/

#include "get_top_n.h"

static float MODEL_GetScore(const uint8_t* tensorData, int index, tensor_type_t tensorType)
{
  switch (tensorType) {
    case kTensorType_FLOAT32:
      return reinterpret_cast<const float*>(tensorData)[index];
    case kTensorType_UINT8:
      return reinterpret_cast<const uint8_t*>(tensorData)[index] / 255.0f;
    case kTensorType_INT8:
      return (static_cast<int>(reinterpret_cast<const int8_t*>(tensorData)[index]) + 128) / 255.0f;
    case kTensorType_INT16:
      return static_cast<float>(reinterpret_cast<const int16_t*>(tensorData)[index]);
    default:
      return 0.0f;
  }
}

void MODEL_GetScores(const uint8_t* tensorData, int tensorSize, tensor_type_t tensorType,
                     float* scores)
{
  for (int i = 0; i < tensorSize; i++) {
    scores[i] = MODEL_GetScore(tensorData, i, tensorType);
  }
}

// Returns the top N confidence values over threshold in the provided vector,
// sorted by confidence in descending order.
void MODEL_GetTopN(const uint8_t* tensorData, int tensorSize, tensor_type_t tensorType,
                   size_t numResults, float threshold, result_t* topResults)
{
  for (size_t i = 0; i < numResults; i++) {
    topResults[i] = {.score = 0.0f, .index = -1};
  }

  const long count = tensorSize;
  for (int i = 0; i < count; i++) {
    const float value = MODEL_GetScore(tensorData, i, tensorType);
    if (value < threshold) {
      continue;
    }

    for (size_t n = 0; n < numResults; n++) {
      if (value > topResults[n].score) {
        for (size_t move = numResults - 1U; move > n; move--) {
          topResults[move] = topResults[move - 1U];
        }
        topResults[n] = {.score = value, .index = i};
        break;
      }
    }
  }
}
